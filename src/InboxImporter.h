#ifndef INBOXIMPORTER_H
#define INBOXIMPORTER_H

#include "TaskStorage.h"
#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QSet>
#include <QStringList>

class InboxImporter
{
public:
    struct Result {
        int added = 0;
        QStringList errors;
    };

    struct SeenFile {
        qint64 size = -1;
        QDateTime modified;
        QString sourceId;
    };

    struct Scan {
        struct Entry {
            QString fileName;
            SeenFile seenFile;
            QJsonObject object;
        };

        QString directory;
        QString lastFile;
        QHash<QString, SeenFile> seen;
        QHash<QString, SeenFile> pendingSeen;
        QList<Entry> entries;
        QStringList errors;
    };

    // File I/O only, so it is safe to run on a worker thread
    Scan scan(const QString& directory, QSet<QString> knownIds) const;
    Result commit(const Scan& scan, TaskStorage& storage, QList<TaskItem>& tasks);
    Result importDirectory(const QString& directory, TaskStorage& storage, QList<TaskItem>& tasks);

private:
    QString m_directory;
    QString m_lastFile;
    // Files already imported; skipped without reading while unchanged
    QHash<QString, SeenFile> m_seen;
};

#endif