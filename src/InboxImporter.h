#ifndef INBOXIMPORTER_H
#define INBOXIMPORTER_H

#include "TaskStorage.h"
#include <QDateTime>
#include <QHash>
#include <QStringList>

class InboxImporter
{
public:
    struct Result {
        int added = 0;
        QStringList errors;
    };

    Result importDirectory(const QString& directory, TaskStorage& storage, QList<TaskItem>& tasks);

private:
    struct SeenFile {
        qint64 size = -1;
        QDateTime modified;
        QString sourceId;
    };

    QString m_directory;
    QString m_lastFile;
    // Files already imported; skipped without reading while unchanged
    QHash<QString, SeenFile> m_seen;
};

#endif