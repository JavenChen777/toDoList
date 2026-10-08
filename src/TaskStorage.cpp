#include "TaskStorage.h"
#include <QFile>
#include <QSaveFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QStandardPaths>
#include <QDir>
#include <QDebug>
#include <algorithm>

TaskStorage::TaskStorage()
    : m_filePath(getDefaultFilePath())
    , m_nextId(1)
{
}

TaskStorage::TaskStorage(const QString& filePath)
    : m_filePath(filePath)
    , m_nextId(1)
{
}

void TaskStorage::setFilePath(const QString& filePath)
{
    if (m_filePath == filePath) {
        return;
    }
    m_filePath = filePath;
    m_loadFailed = false;
}

QString TaskStorage::getDefaultFilePath() const
{
    QString dataPath = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir dir(dataPath);
    if (!dir.exists()) {
        dir.mkpath(".");
    }
    return dir.filePath("tasks.json");
}

bool TaskStorage::saveTasks(const QList<TaskItem>& tasks)
{
    return saveDocument(tasks, m_importedIds);
}

bool TaskStorage::saveImportedTasks(const QList<TaskItem>& tasks, const QSet<QString>& sourceIds)
{
    return saveDocument(tasks, m_importedIds | sourceIds);
}

bool TaskStorage::saveDocument(const QList<TaskItem>& tasks, const QSet<QString>& sourceIds)
{
    if (m_loadFailed) {
        m_lastError = QStringLiteral("Task loading failed; recover the data before saving.");
        return false;
    }
    // 如果原文件存在，先尝试创建备份
    QFile existingFile(m_filePath);
    if (existingFile.exists() && existingFile.size() > 0) {
        // 关键修复：先验证原文件是否有效
        // 只有当原文件是有效的JSON时，才将其作为备份覆盖 .backup 文件
        // 这样即使当前加载失败（原文件损坏），退出时也不会用损坏的文件覆盖掉之前完好的备份
        bool isValid = false;
        if (existingFile.open(QIODevice::ReadOnly)) {
            QByteArray data = existingFile.readAll();
            existingFile.close();
            QJsonParseError error;
            QJsonDocument doc = QJsonDocument::fromJson(data, &error);
            // 必须是有效的JSON且是对象结构
            if (error.error == QJsonParseError::NoError && doc.isObject()) {
                isValid = true;
            }
        }

        if (isValid) {
            if (!createBackup()) {
                // 备份失败，记录警告但继续保存
                qWarning() << "警告: 创建备份失败:" << m_lastError;
            }
        } else {
            // 如果原文件损坏，不要覆盖备份！
            // 另外保存一份损坏的文件供分析
            qWarning() << "警告: 检测到原文件已损坏，跳过备份以保护现有备份文件";
            QString corruptedPath = m_filePath + ".corrupted";
            // 如果存在旧的.corrupted文件，删除之
            QFile::remove(corruptedPath);
            QFile::copy(m_filePath, corruptedPath);
        }
    }

    QJsonArray taskArray;
    for (const TaskItem& task : tasks) {
        taskArray.append(task.toJson());
    }

    QJsonObject root;
    root["version"] = "1.0";
    root["tasks"] = taskArray;
    QStringList sortedIds(sourceIds.begin(), sourceIds.end());
    std::sort(sortedIds.begin(), sortedIds.end());
    root["importedIds"] = QJsonArray::fromStringList(sortedIds);
    QByteArray data = QJsonDocument(root).toJson(QJsonDocument::Indented);
    QSaveFile file(m_filePath);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        m_lastError = QStringLiteral("Unable to save tasks: %1").arg(file.errorString());
        return false;
    }

    m_importedIds = sourceIds;
    updateNextId(tasks);
    m_lastError.clear();
    return true;
}

QList<TaskItem> TaskStorage::loadTasks()
{
    QList<TaskItem> tasks;
    loadTasksSafe(tasks);
    return tasks;
}

bool TaskStorage::readImportedIds(const QJsonObject& root)
{
    if (!root.value("tasks").isArray()
        || (root.contains("importedIds") && !root.value("importedIds").isArray())) {
        m_lastError = QStringLiteral("Invalid task document or imported IDs.");
        return false;
    }
    for (const QJsonValue& value : root.value("tasks").toArray()) {
        if (!value.isObject()) {
            m_lastError = QStringLiteral("Invalid task entry.");
            return false;
        }
    }
    QSet<QString> ids;
    for (const QJsonValue& value : root.value("importedIds").toArray()) {
        if (!value.isString() || value.toString().trimmed().isEmpty()) {
            m_lastError = QStringLiteral("Invalid imported task ID.");
            return false;
        }
        ids.insert(value.toString());
    }
    m_importedIds = ids;
    return true;
}

int TaskStorage::getNextId() const
{
    return m_nextId;
}

void TaskStorage::updateNextId(const QList<TaskItem>& tasks)
{
    m_nextId = 1;
    for (const TaskItem& task : tasks) {
        if (task.id() >= m_nextId) {
            m_nextId = task.id() + 1;
        }
    }
}

bool TaskStorage::loadTasksSafe(QList<TaskItem>& tasks)
{
    QFile file(m_filePath);
    m_loadFailed = true;
    if (!file.exists() && !hasBackup()) {
        // 文件不存在，返回true但tasks保持不变
        m_lastError.clear();
        updateNextId(tasks);
        m_loadFailed = false;
        return true;
    }

    if (!file.open(QIODevice::ReadOnly)) {
        m_lastError = QString("无法打开文件进行读取: %1").arg(file.errorString());
        return false;
    }

    QByteArray data = file.readAll();
    file.close();

    // 检查文件是否为空
    if (data.isEmpty()) {
        m_lastError = "文件为空";
        return false;
    }

    QJsonParseError parseError;
    QJsonDocument doc = QJsonDocument::fromJson(data, &parseError);

    if (parseError.error != QJsonParseError::NoError) {
        m_lastError = QString("JSON 解析错误: %1 (位置: %2)").arg(parseError.errorString()).arg(parseError.offset);
        return false;
    }

    if (!doc.isObject()) {
        m_lastError = "无效的 JSON 格式";
        return false;
    }

    QJsonObject root = doc.object();
    if (!readImportedIds(root)) {
        return false;
    }
    QJsonArray taskArray = root["tasks"].toArray();

    QList<TaskItem> loadedTasks;
    for (const QJsonValue& value : taskArray) {
        if (value.isObject()) {
            TaskItem task = TaskItem::fromJson(value.toObject());
            loadedTasks.append(task);
        }
    }

    // 只有成功加载后才更新传入的tasks
    tasks = loadedTasks;
    updateNextId(tasks);
    m_loadFailed = false;
    m_lastError.clear();
    return true;
}

QString TaskStorage::getBackupFilePath() const
{
    return m_filePath + ".backup";
}

bool TaskStorage::createBackup()
{
    QFile sourceFile(m_filePath);
    if (!sourceFile.exists()) {
        return true; // 源文件不存在，无需备份
    }

    if (!sourceFile.open(QIODevice::ReadOnly)) {
        m_lastError = sourceFile.errorString();
        return false;
    }
    QByteArray data = sourceFile.readAll();
    QSaveFile backup(getBackupFilePath());
    if (!backup.open(QIODevice::WriteOnly) || backup.write(data) != data.size() || !backup.commit()) {
        m_lastError = backup.errorString();
        return false;
    }

    m_lastError.clear();
    return true;
}

bool TaskStorage::restoreFromBackup()
{
    QString backupPath = getBackupFilePath();
    QFile backupFile(backupPath);
    
    if (!backupFile.exists()) {
        m_lastError = "备份文件不存在";
        return false;
    }

    TaskStorage backupStorage(backupPath);
    QList<TaskItem> tasks;
    if (!backupStorage.loadTasksSafe(tasks)) {
        m_lastError = backupStorage.lastError();
        return false;
    }
    if (!backupFile.open(QIODevice::ReadOnly)) {
        m_lastError = backupFile.errorString();
        return false;
    }
    QByteArray data = backupFile.readAll();
    QSaveFile target(m_filePath);
    if (!target.open(QIODevice::WriteOnly) || target.write(data) != data.size() || !target.commit()) {
        m_lastError = target.errorString();
        return false;
    }

    m_importedIds = backupStorage.importedIds();
    updateNextId(tasks);
    m_loadFailed = false;
    m_lastError.clear();
    return true;
}

QList<TaskItem> TaskStorage::loadFromBackup()
{
    QString backupPath = getBackupFilePath();
    QFile file(backupPath);
    
    QList<TaskItem> tasks;
    m_loadFailed = true;
    
    if (!file.exists()) {
        m_lastError = "备份文件不存在";
        return tasks;
    }

    if (!file.open(QIODevice::ReadOnly)) {
        m_lastError = QString("无法打开备份文件: %1").arg(file.errorString());
        return tasks;
    }

    QByteArray data = file.readAll();
    file.close();

    QJsonParseError parseError;
    QJsonDocument doc = QJsonDocument::fromJson(data, &parseError);

    if (parseError.error != QJsonParseError::NoError) {
        m_lastError = QString("备份文件 JSON 解析错误: %1").arg(parseError.errorString());
        return tasks;
    }

    if (!doc.isObject()) {
        m_lastError = "备份文件无效的 JSON 格式";
        return tasks;
    }

    QJsonObject root = doc.object();
    if (!readImportedIds(root)) {
        return tasks;
    }
    QJsonArray taskArray = root["tasks"].toArray();

    for (const QJsonValue& value : taskArray) {
        if (value.isObject()) {
            TaskItem task = TaskItem::fromJson(value.toObject());
            tasks.append(task);
        }
    }

    updateNextId(tasks);
    m_loadFailed = false;
    m_lastError.clear();
    return tasks;
}

bool TaskStorage::hasBackup() const
{
    QFile backupFile(getBackupFilePath());
    return backupFile.exists() && backupFile.size() > 0;
}
