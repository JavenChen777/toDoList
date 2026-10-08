#ifndef INBOXIMPORTER_H
#define INBOXIMPORTER_H

#include "TaskStorage.h"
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
    QString m_directory;
    QString m_lastFile;
};

#endif