#include <QtTest>
#include <QTemporaryDir>
#include <QFile>
#include "TaskStorage.h"
#include "InboxImporter.h"
#include <QJsonDocument>
#include <QSettings>
#include <QLineEdit>
#include <QPushButton>
#include <QDialogButtonBox>
#include <QGroupBox>
#include "SettingsDialog.h"
#ifdef Q_OS_WIN
#include <windows.h>
#endif

static bool publishTask(const QString& path, const QString& sourceId, const QString& title = "Mail task")
{
    QFile file(path);
    QJsonObject object{{"version", 1}, {"sourceId", sourceId}, {"title", title}};
    QByteArray data = QJsonDocument(object).toJson();
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

class InboxImportTests : public QObject
{
    Q_OBJECT
    QTemporaryDir m_settingsDir;
private slots:
    void initTestCase()
    {
        QVERIFY(m_settingsDir.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDir.path());
    }

    void settingsDirectoryPersistsAndClears()
    {
        SettingsDialog dialog;
        auto field = dialog.findChild<QLineEdit*>("inboxPathLineEdit");
        auto browse = dialog.findChild<QPushButton*>("inboxBrowseButton");
        auto buttons = dialog.findChild<QDialogButtonBox*>("buttonBox");
        auto group = dialog.findChild<QGroupBox*>("inboxGroup");
        QVERIFY(group);
        QCOMPARE(group->title(), QString::fromUtf8("远程待办"));
        QVERIFY(field && browse && buttons);
        QVERIFY(field->text().isEmpty());
        QVERIFY(field->isClearButtonEnabled());
        QVERIFY(!browse->icon().isNull());
        QVERIFY(!browse->toolTip().isEmpty());
        field->setText(m_settingsDir.filePath("inbox"));
        dialog.show();
        QCoreApplication::processEvents();
        QVERIFY(dialog.rect().contains(QRect(field->mapTo(&dialog, QPoint()), field->size())));
        QVERIFY(!dialog.grab().isNull());
        buttons->button(QDialogButtonBox::Ok)->click();
        SettingsDialog reopened;
        auto reopenedField = reopened.findChild<QLineEdit*>("inboxPathLineEdit");
        QCOMPARE(reopenedField->text(), m_settingsDir.filePath("inbox"));
        reopenedField->clear();
        reopened.findChild<QDialogButtonBox*>("buttonBox")->button(QDialogButtonBox::Ok)->click();
        QSettings settings("TodoList", "TodoListApp");
        QVERIFY(settings.value("inboxPath").toString().isEmpty());
    }

    void rejectsInvalidFields_data()
    {
        QTest::addColumn<QJsonObject>("object");
        QJsonObject valid{{"version", 1}, {"sourceId", "source"}, {"title", "Task"}};
        const QList<QPair<QString, QJsonValue>> invalid{
            {"version", 2}, {"version", "1"}, {"sourceId", " "}, {"title", ""},
            {"title", 42}, {"priority", 0}, {"priority", 6}, {"priority", 2.5},
            {"priority", "3"}, {"description", QJsonValue::Null}, {"category", 42},
            {"dueDate", "not-a-date"}, {"tags", "tag"}, {"tags", QJsonArray{42}}
        };
        int index = 0;
        for (const auto& entry : invalid) {
            QJsonObject object = valid;
            object[entry.first] = entry.second;
            QTest::newRow(qPrintable(QString::number(index++))) << object;
        }
    }

    void rejectsInvalidFields()
    {
        QFETCH(QJsonObject, object);
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkdir("inbox"));
        QFile file(dir.filePath("inbox/task.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write(QJsonDocument(object).toJson()) > 0);
        file.close();
        TaskStorage storage(dir.filePath("tasks.json"));
        InboxImporter importer;
        QList<TaskItem> tasks;
        auto result = importer.importDirectory(dir.filePath("inbox"), storage, tasks);
        QCOMPARE(result.added, 0);
        QVERIFY(!result.errors.isEmpty());
        QVERIFY(tasks.isEmpty());
        QVERIFY(!QFile::exists(storage.filePath()));
    }

    void validatesSizeAndMapsOptionalFields()
    {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkdir("inbox"));
        QFile oversized(dir.filePath("inbox/large.json"));
        QVERIFY(oversized.open(QIODevice::WriteOnly));
        QCOMPARE(oversized.write(QByteArray(256 * 1024 + 1, ' ')), qint64(256 * 1024 + 1));
        oversized.close();
        QJsonObject object{{"version", 1}, {"sourceId", "source"}, {"title", QString::fromUtf8("邮件待办")},
                           {"description", "Summary"}, {"category", "Work"}, {"priority", 5},
                           {"dueDate", "2026-10-09T18:00:00+08:00"}, {"tags", QJsonArray{"mail", "urgent"}}};
        QFile valid(dir.filePath("inbox/valid.json"));
        QVERIFY(valid.open(QIODevice::WriteOnly));
        QVERIFY(valid.write(QJsonDocument(object).toJson()) > 0);
        valid.close();
        TaskStorage storage(dir.filePath("tasks.json"));
        InboxImporter importer;
        QList<TaskItem> tasks;
        auto result = importer.importDirectory(dir.filePath("inbox"), storage, tasks);
        QCOMPARE(result.added, 1);
        QVERIFY(!result.errors.isEmpty());
        QCOMPARE(tasks.first().title(), object.value("title").toString());
        QCOMPARE(tasks.first().description(), QString("Summary"));
        QCOMPARE(tasks.first().category(), QString("Work"));
        QCOMPARE(tasks.first().priority(), 5);
        QVERIFY(tasks.first().dueDate().isValid());
        QCOMPARE(tasks.first().tags(), QStringList({"mail", "urgent"}));
    }

    void importsIdempotentlyAndRetainsFiles()
    {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkdir("inbox"));
        QString inbox = dir.filePath("inbox");
        QVERIFY(publishTask(inbox + "/first.json", "mail/task-1"));
        QVERIFY(publishTask(inbox + "/duplicate.json", "mail/task-1"));
        QVERIFY(publishTask(inbox + "/second.json", "mail/task-2"));
        TaskStorage storage(dir.filePath("tasks.json"));
        InboxImporter importer;
        QList<TaskItem> tasks;
        QCOMPARE(importer.importDirectory(inbox, storage, tasks).added, 2);
        QCOMPARE(tasks.size(), 2);
        QVERIFY(tasks[0].id() != tasks[1].id());
        QVERIFY(QFile::exists(inbox + "/first.json"));
        QCOMPARE(importer.importDirectory(inbox, storage, tasks).added, 0);
        tasks[0].markAsCompleted();
        tasks.removeLast();
        QVERIFY(storage.saveTasks(tasks));
        TaskStorage restarted(storage.filePath());
        QVERIFY(restarted.loadTasksSafe(tasks));
        InboxImporter restartedImporter;
        QCOMPARE(restartedImporter.importDirectory(inbox, restarted, tasks).added, 0);
        QCOMPARE(tasks.size(), 1);
        QCOMPARE(tasks.first().status(), TaskItem::Completed);
    }

    void retriesFailedCommitAndPartialSync()
    {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkdir("inbox"));
        QString inbox = dir.filePath("inbox");
        QFile partial(inbox + "/partial.json");
        QVERIFY(partial.open(QIODevice::WriteOnly));
        QVERIFY(partial.write("{\"version\":1,") > 0);
        partial.close();
        QVERIFY(publishTask(inbox + "/valid.json", "mail/task-1"));
        TaskStorage storage(dir.filePath("missing/tasks.json"));
        InboxImporter importer;
        QList<TaskItem> tasks;
        auto failed = importer.importDirectory(inbox, storage, tasks);
        QCOMPARE(failed.added, 0);
        QVERIFY(!failed.errors.isEmpty());
        QVERIFY(tasks.isEmpty());
        QVERIFY(storage.importedIds().isEmpty());
        QVERIFY(QDir(dir.path()).mkdir("missing"));
        QVERIFY(publishTask(partial.fileName(), "mail/task-2"));
        QCOMPARE(importer.importDirectory(inbox, storage, tasks).added, 2);
        QCOMPARE(tasks.size(), 2);
        QCOMPARE(importer.importDirectory(inbox, storage, tasks).added, 0);
    }

    void rotatesPastInvalidFiles()
    {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkdir("inbox"));
        QString inbox = dir.filePath("inbox");
        for (int index = 0; index < 140; ++index) {
            QVERIFY(publishTask(inbox + QString("/%1.json").arg(index, 3, 10, QChar('0')), "", "Invalid"));
        }
        QVERIFY(publishTask(inbox + "/z-valid.json", "source"));
        TaskStorage storage(dir.filePath("tasks.json"));
        InboxImporter importer;
        QList<TaskItem> tasks;
        QCOMPARE(importer.importDirectory(inbox, storage, tasks).added, 0);
        QCOMPARE(importer.importDirectory(inbox, storage, tasks).added, 1);
    }

    void handlesUnavailableDirectoryAndBlockedDatabase()
    {
        QTemporaryDir dir;
        TaskStorage storage(dir.filePath("tasks.json"));
        InboxImporter importer;
        QList<TaskItem> tasks;
        QVERIFY(!importer.importDirectory(dir.filePath("inbox"), storage, tasks).errors.isEmpty());
        QVERIFY(QDir(dir.path()).mkdir("inbox"));
        QVERIFY(publishTask(dir.filePath("inbox/task.json"), "source"));
        QFile file(storage.filePath());
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write("broken") > 0);
        file.close();
        QVERIFY(!storage.loadTasksSafe(tasks));
        QCOMPARE(importer.importDirectory(dir.filePath("inbox"), storage, tasks).added, 0);
        QVERIFY(tasks.isEmpty());
        QVERIFY(storage.importedIds().isEmpty());
    }

    void persistsIdsWithTasks()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QString path = dir.filePath("tasks.json");
        TaskStorage storage(path);
        QList<TaskItem> tasks{TaskItem(1, "Mail task")};
        QVERIFY(storage.saveImportedTasks(tasks, {"mail-1/task-1"}));
        TaskStorage restarted(path);
        QList<TaskItem> loaded;
        QVERIFY(restarted.loadTasksSafe(loaded));
        QCOMPARE(loaded.size(), 1);
        QVERIFY(restarted.importedIds().contains("mail-1/task-1"));
        QVERIFY(restarted.saveTasks({}));
        TaskStorage afterDeletion(path);
        QVERIFY(afterDeletion.loadTasksSafe(loaded));
        QVERIFY(loaded.isEmpty());
        QVERIFY(afterDeletion.importedIds().contains("mail-1/task-1"));
    }

    void changingToNewDataPathPreservesTasksAndIds()
    {
        QTemporaryDir dir;
        TaskStorage storage(dir.filePath("original.json"));
        QList<TaskItem> tasks{TaskItem(4, "Existing mail task")};
        QVERIFY(storage.saveImportedTasks(tasks, {"mail/task"}));
        storage.setFilePath(dir.filePath("new.json"));
        QVERIFY(storage.loadTasksSafe(tasks));
        QCOMPARE(tasks.size(), 1);
        QCOMPARE(storage.getNextId(), 5);
        QVERIFY(storage.importedIds().contains("mail/task"));
        QVERIFY(storage.saveTasks(tasks));
        TaskStorage restarted(storage.filePath());
        QVERIFY(restarted.loadTasksSafe(tasks));
        QCOMPARE(tasks.size(), 1);
        QVERIFY(restarted.importedIds().contains("mail/task"));
    }

    void failedCommitDoesNotRecordIds()
    {
        QTemporaryDir dir;
        TaskStorage storage(dir.filePath("missing/tasks.json"));
        QVERIFY(!storage.saveImportedTasks({TaskItem(1, "Task")}, {"source"}));
        QVERIFY(storage.importedIds().isEmpty());
        QCOMPARE(storage.getNextId(), 1);
        QVERIFY(QDir(dir.path()).mkdir("missing"));
        QVERIFY(storage.saveImportedTasks({TaskItem(1, "Task")}, {"source"}));
        QVERIFY(storage.importedIds().contains("source"));
    }

#ifdef Q_OS_WIN
    void failedReplacementPreservesOriginal()
    {
        QTemporaryDir dir;
        QString path = dir.filePath("tasks.json");
        TaskStorage storage(path);
        QList<TaskItem> tasks{TaskItem(1, "Original")};
        QVERIFY(storage.saveImportedTasks(tasks, {"original"}));
        HANDLE handle = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_READ,
                                    FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        QVERIFY(handle != INVALID_HANDLE_VALUE);
        QList<TaskItem> candidates = tasks;
        candidates.append(TaskItem(2, "New"));
        bool saved = storage.saveImportedTasks(candidates, {"new"});
        CloseHandle(handle);
        QVERIFY(!saved);
        QVERIFY(!storage.importedIds().contains("new"));
        QCOMPARE(storage.getNextId(), 2);
        TaskStorage restarted(path);
        QList<TaskItem> loaded;
        QVERIFY(restarted.loadTasksSafe(loaded));
        QCOMPARE(loaded.size(), 1);
        QCOMPARE(loaded.first().title(), QString("Original"));
        QVERIFY(restarted.importedIds().contains("original"));
        QVERIFY(!restarted.importedIds().contains("new"));
        QVERIFY(storage.saveImportedTasks(candidates, {"new"}));
    }
#endif

    void invalidLedgerBlocksLoading()
    {
        QTemporaryDir dir;
        QFile file(dir.filePath("tasks.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write("{\"tasks\":[],\"importedIds\":[42]}") > 0);
        file.close();
        TaskStorage storage(file.fileName());
        QList<TaskItem> tasks{TaskItem(1, "In memory")};
        QVERIFY(!storage.loadTasksSafe(tasks));
        QCOMPARE(tasks.size(), 1);
        QVERIFY(!storage.saveTasks({}));
    }

    void missingPrimaryWithBackupRequiresRecovery()
    {
        QTemporaryDir dir;
        TaskStorage storage(dir.filePath("tasks.json"));
        QVERIFY(storage.saveImportedTasks({TaskItem(1, "Task")}, {"source"}));
        QVERIFY(storage.createBackup());
        QVERIFY(QFile::remove(storage.filePath()));
        TaskStorage restarted(storage.filePath());
        QList<TaskItem> tasks;
        QVERIFY(!restarted.loadTasksSafe(tasks));
        QVERIFY(!restarted.saveTasks({}));
        tasks = restarted.loadFromBackup();
        QCOMPARE(tasks.size(), 1);
        QVERIFY(restarted.importedIds().contains("source"));
        QVERIFY(restarted.saveTasks(tasks));
    }

    void failedLoadBlocksSavingAndAllowsRecovery()
    {
        QTemporaryDir dir;
        QString path = dir.filePath("tasks.json");
        TaskStorage storage(path);
        QVERIFY(storage.saveImportedTasks({TaskItem(1, "Task")}, {"source"}));
        QVERIFY(storage.createBackup());
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("broken"), qint64(6));
        file.close();
        QList<TaskItem> tasks;
        QVERIFY(!storage.loadTasksSafe(tasks));
        QVERIFY(!storage.isWritable());
        QVERIFY(!storage.saveTasks({}));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("broken"));
        file.close();
        QVERIFY(storage.restoreFromBackup());
        QVERIFY(storage.loadTasksSafe(tasks));
        QCOMPARE(tasks.size(), 1);
        QVERIFY(storage.importedIds().contains("source"));
    }

    void readsLegacyDocument()
    {
        QTemporaryDir dir;
        QFile file(dir.filePath("tasks.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write("{\"version\":\"1.0\",\"tasks\":[]}") > 0);
        file.close();
        TaskStorage storage(file.fileName());
        QList<TaskItem> tasks;
        QVERIFY(storage.loadTasksSafe(tasks));
        QVERIFY(storage.importedIds().isEmpty());
    }
};

QTEST_MAIN(InboxImportTests)
#include "InboxImportTests.moc"