#include "InboxImporter.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <limits>

namespace {
constexpr qint64 MaxFileBytes = 256 * 1024;
constexpr qint64 MaxScanBytes = 4 * 1024 * 1024;
constexpr int MaxScanFiles = 128;

QString validateTask(const QJsonObject& object)
{
    if (object.value("version").toDouble(-1) != 1) {
        return QStringLiteral("Unsupported or missing version.");
    }
    for (const QString& field : {QStringLiteral("sourceId"), QStringLiteral("title")}) {
        QJsonValue value = object.value(field);
        if (!value.isString() || value.toString().trimmed().isEmpty() || value.toString().size() > 512) {
            return QStringLiteral("Invalid %1.").arg(field);
        }
    }
    for (const QString& field : {QStringLiteral("description"), QStringLiteral("category"), QStringLiteral("dueDate")}) {
        int limit = field == "description" ? 65536 : (field == "category" ? 128 : 64);
        if (object.contains(field) && (!object.value(field).isString() || object.value(field).toString().size() > limit)) {
            return QStringLiteral("Invalid %1.").arg(field);
        }
    }
    if (object.contains("priority")) {
        QJsonValue value = object.value("priority");
        double priority = value.toDouble(-1);
        if (!value.isDouble() || priority < 1 || priority > 5 || priority != value.toInt(-1)) {
            return QStringLiteral("Priority must be an integer from 1 to 5.");
        }
    }
    QString dueDate = object.value("dueDate").toString();
    if (!dueDate.isEmpty() && !QDateTime::fromString(dueDate, Qt::ISODate).isValid()) {
        return QStringLiteral("Invalid ISO 8601 dueDate.");
    }
    if (object.contains("tags")) {
        QJsonValue value = object.value("tags");
        if (!value.isArray() || value.toArray().size() > 32) {
            return QStringLiteral("Invalid tags array.");
        }
        for (const QJsonValue& tag : value.toArray()) {
            if (!tag.isString() || tag.toString().size() > 128) {
                return QStringLiteral("Invalid tag.");
            }
        }
    }
    return {};
}
}

InboxImporter::Result InboxImporter::importDirectory(const QString& directory, TaskStorage& storage, QList<TaskItem>& tasks)
{
    Result result;
    if (directory.trimmed().isEmpty()) {
        return result;
    }
    if (!storage.isWritable()) {
        result.errors.append(QStringLiteral("Inbox import paused: recover the task database first."));
        return result;
    }
    QDir dir(directory);
    if (!dir.exists() || !QFileInfo(directory).isReadable()) {
        result.errors.append(QStringLiteral("Inbox directory unavailable: %1").arg(directory));
        return result;
    }
    if (m_directory != dir.absolutePath()) {
        m_directory = dir.absolutePath();
        m_lastFile.clear();
        m_seen.clear();
    }
    QFileInfoList infos = dir.entryInfoList({"*.json"}, QDir::Files | QDir::NoSymLinks);
    std::sort(infos.begin(), infos.end(), [](const QFileInfo& a, const QFileInfo& b) {
        return a.fileName() < b.fileName();
    });
    if (infos.isEmpty()) {
        m_lastFile.clear();
        m_seen.clear();
        return result;
    }
    QHash<QString, SeenFile> seen;
    auto next = std::upper_bound(infos.begin(), infos.end(), m_lastFile,
        [](const QString& name, const QFileInfo& info) { return name < info.fileName(); });
    int start = next == infos.end() ? 0 : int(next - infos.begin());
    QList<TaskItem> candidates = tasks;
    QSet<QString> knownIds = storage.importedIds();
    QSet<QString> newIds;
    QHash<QString, QJsonObject> batchObjects;
    QHash<QString, SeenFile> pendingSeen;
    qint64 bytesRead = 0;
    int filesRead = 0;
    int nextId = storage.getNextId();
    for (const QFileInfo& info : infos) {
        auto cached = m_seen.constFind(info.fileName());
        if (cached != m_seen.constEnd() && cached->size == info.size()
            && cached->modified == info.lastModified() && knownIds.contains(cached->sourceId)) {
            seen.insert(info.fileName(), *cached);
        }
    }
    for (int offset = 0; offset < int(infos.size()) && filesRead < MaxScanFiles && bytesRead < MaxScanBytes; ++offset) {
        const QFileInfo& info = infos[(start + offset) % infos.size()];
        QString name = info.fileName();
        if (seen.contains(name)) {
            continue;
        }
        m_lastFile = name;
        ++filesRead;
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly)) {
            result.errors.append(QStringLiteral("%1: %2").arg(name, file.errorString()));
            continue;
        }
        if (file.size() > MaxFileBytes) {
            result.errors.append(QStringLiteral("%1: file exceeds 256 KiB.").arg(name));
            continue;
        }
        QByteArray data = file.read(MaxFileBytes + 1);
        bytesRead += data.size();
        QJsonParseError error;
        QJsonDocument document = QJsonDocument::fromJson(data, &error);
        if (file.error() != QFileDevice::NoError || data.size() > MaxFileBytes
            || error.error != QJsonParseError::NoError || !document.isObject()) {
            result.errors.append(QStringLiteral("%1: incomplete or invalid JSON; will retry.").arg(name));
            continue;
        }
        QJsonObject object = document.object();
        QString validationError = validateTask(object);
        if (!validationError.isEmpty()) {
            result.errors.append(QStringLiteral("%1: %2").arg(name, validationError));
            continue;
        }
        QString sourceId = object.value("sourceId").toString();
        SeenFile seenFile{info.size(), info.lastModified(), sourceId};
        if (knownIds.contains(sourceId)) {
            if (!newIds.contains(sourceId)) {
                seen.insert(name, seenFile);
            } else {
                pendingSeen.insert(name, seenFile);
            }
            if (batchObjects.contains(sourceId) && batchObjects.value(sourceId) != object) {
                result.errors.append(QStringLiteral("%1: conflicting sourceId; keeping the first task.").arg(name));
            }
            continue;
        }
        if (nextId == std::numeric_limits<int>::max()) {
            result.errors.append(QStringLiteral("Task ID limit reached."));
            break;
        }
        TaskItem task(nextId++, object.value("title").toString(), object.value("description").toString());
        task.setCategory(object.value("category").toString());
        task.setPriority(object.value("priority").toInt(3));
        QString dueDate = object.value("dueDate").toString();
        if (!dueDate.isEmpty()) {
            task.setDueDate(QDateTime::fromString(dueDate, Qt::ISODate));
        }
        QStringList tags;
        for (const QJsonValue& tag : object.value("tags").toArray()) {
            tags.append(tag.toString());
        }
        task.setTags(tags);
        candidates.append(task);
        knownIds.insert(sourceId);
        newIds.insert(sourceId);
        batchObjects.insert(sourceId, object);
        pendingSeen.insert(name, seenFile);
    }
    if (!newIds.isEmpty()) {
        if (!storage.saveImportedTasks(candidates, newIds)) {
            m_seen = seen;
            result.errors.append(QStringLiteral("Inbox save failed; files retained for retry: %1").arg(storage.lastError()));
            return result;
        }
        tasks = candidates;
        result.added = int(newIds.size());
    }
    seen.insert(pendingSeen);
    m_seen = seen;
    return result;
}