#include "MemoStorage.h"
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QStandardPaths>
#include <QDir>
#include <QFileInfo>
#include <QUuid>
#include <QDebug>

namespace {
const char* kDateFormat = "yyyy-MM-dd HH:mm:ss";

QString escapeLike(const QString& text)
{
    QString out = text;
    out.replace('\\', "\\\\");
    out.replace('%', "\\%");
    out.replace('_', "\\_");
    return out;
}
}

QString MemoStorage::defaultPath()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).filePath("memos.db");
}

MemoStorage::MemoStorage(const QString& dbPath)
    : m_connectionName("memo_" + QUuid::createUuid().toString(QUuid::WithoutBraces))
    , m_dbPath(dbPath.trimmed().isEmpty() ? defaultPath() : QDir::fromNativeSeparators(dbPath.trimmed()))
{
    QDir().mkpath(QFileInfo(m_dbPath).absolutePath());
    if (!QSqlDatabase::isDriverAvailable("QSQLITE")) {
        m_lastError = "SQLite driver not available";
        return;
    }

    QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", m_connectionName);
    db.setDatabaseName(m_dbPath);
    if (!db.open()) {
        m_lastError = db.lastError().text();
        return;
    }
    m_open = initSchema();
}

MemoStorage::~MemoStorage()
{
    {
        QSqlDatabase db = QSqlDatabase::database(m_connectionName, false);
        if (db.isValid()) {
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(m_connectionName);
}

bool MemoStorage::initSchema()
{
    QSqlDatabase db = QSqlDatabase::database(m_connectionName);
    QSqlQuery q(db);
    q.exec("PRAGMA journal_mode=WAL");
    if (!q.exec("CREATE TABLE IF NOT EXISTS memos ("
                "id INTEGER PRIMARY KEY AUTOINCREMENT,"
                "title TEXT NOT NULL,"
                "content TEXT NOT NULL DEFAULT '',"
                "memo_date TEXT NOT NULL,"
                "created_at TEXT NOT NULL,"
                "updated_at TEXT NOT NULL,"
                "source_task_id INTEGER NOT NULL DEFAULT 0)")) {
        m_lastError = q.lastError().text();
        return false;
    }
    if (!q.exec("CREATE INDEX IF NOT EXISTS idx_memos_date ON memos(memo_date)")) {
        m_lastError = q.lastError().text();
        return false;
    }
    return true;
}

int MemoStorage::addMemo(const MemoItem& memo)
{
    if (!m_open) {
        return -1;
    }
    QSqlQuery q(QSqlDatabase::database(m_connectionName));
    q.prepare("INSERT INTO memos (title, content, memo_date, created_at, updated_at, source_task_id) "
              "VALUES (?, ?, ?, ?, ?, ?)");
    const QDateTime now = QDateTime::currentDateTime();
    q.addBindValue(memo.title);
    q.addBindValue(memo.content);
    q.addBindValue((memo.memoDate.isValid() ? memo.memoDate : now).toString(kDateFormat));
    q.addBindValue(now.toString(kDateFormat));
    q.addBindValue(now.toString(kDateFormat));
    q.addBindValue(memo.sourceTaskId);
    if (!q.exec()) {
        m_lastError = q.lastError().text();
        return -1;
    }
    return q.lastInsertId().toInt();
}

bool MemoStorage::updateMemo(const MemoItem& memo)
{
    if (!m_open) {
        return false;
    }
    QSqlQuery q(QSqlDatabase::database(m_connectionName));
    q.prepare("UPDATE memos SET title = ?, content = ?, memo_date = ?, updated_at = ? WHERE id = ?");
    q.addBindValue(memo.title);
    q.addBindValue(memo.content);
    q.addBindValue(memo.memoDate.toString(kDateFormat));
    q.addBindValue(QDateTime::currentDateTime().toString(kDateFormat));
    q.addBindValue(memo.id);
    if (!q.exec()) {
        m_lastError = q.lastError().text();
        return false;
    }
    return true;
}

bool MemoStorage::removeMemo(int id)
{
    if (!m_open) {
        return false;
    }
    QSqlQuery q(QSqlDatabase::database(m_connectionName));
    q.prepare("DELETE FROM memos WHERE id = ?");
    q.addBindValue(id);
    if (!q.exec()) {
        m_lastError = q.lastError().text();
        return false;
    }
    return true;
}

QList<MemoItem> MemoStorage::query(const QString& keyword, const QDate& fromDate,
                                   const QDate& toDate, bool newestFirst) const
{
    QList<MemoItem> result;
    if (!m_open) {
        return result;
    }

    QString sql = "SELECT id, title, content, memo_date, created_at, updated_at, source_task_id FROM memos WHERE 1=1";
    const QString kw = keyword.trimmed();
    if (!kw.isEmpty()) {
        sql += " AND (title LIKE ? ESCAPE '\\' OR content LIKE ? ESCAPE '\\')";
    }
    if (fromDate.isValid()) {
        sql += " AND memo_date >= ?";
    }
    if (toDate.isValid()) {
        sql += " AND memo_date < ?";
    }
    sql += newestFirst ? " ORDER BY memo_date DESC, id DESC" : " ORDER BY memo_date ASC, id ASC";

    QSqlQuery q(QSqlDatabase::database(m_connectionName));
    q.prepare(sql);
    if (!kw.isEmpty()) {
        const QString pattern = "%" + escapeLike(kw) + "%";
        q.addBindValue(pattern);
        q.addBindValue(pattern);
    }
    if (fromDate.isValid()) {
        q.addBindValue(QDateTime(fromDate, QTime(0, 0)).toString(kDateFormat));
    }
    if (toDate.isValid()) {
        q.addBindValue(QDateTime(toDate.addDays(1), QTime(0, 0)).toString(kDateFormat));
    }
    if (!q.exec()) {
        m_lastError = q.lastError().text();
        return result;
    }

    while (q.next()) {
        MemoItem m;
        m.id = q.value(0).toInt();
        m.title = q.value(1).toString();
        m.content = q.value(2).toString();
        m.memoDate = QDateTime::fromString(q.value(3).toString(), kDateFormat);
        m.createdAt = QDateTime::fromString(q.value(4).toString(), kDateFormat);
        m.updatedAt = QDateTime::fromString(q.value(5).toString(), kDateFormat);
        m.sourceTaskId = q.value(6).toInt();
        result.append(m);
    }
    return result;
}
