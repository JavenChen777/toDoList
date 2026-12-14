#ifndef MEMOSTORAGE_H
#define MEMOSTORAGE_H

#include <QString>
#include <QList>
#include <QDate>
#include <QDateTime>

/**
 * @brief 备忘录数据结构
 */
struct MemoItem
{
    int id = 0;
    QString title;
    QString content;
    QDateTime memoDate;     // 备忘日期（用于排序和筛选）
    QDateTime createdAt;
    QDateTime updatedAt;
    int sourceTaskId = 0;   // 来源任务ID，0 表示手动创建
};

/**
 * @brief 备忘录 SQLite 存储
 */
class MemoStorage
{
public:
    // dbPath 为空时使用 AppData 下的 memos.db
    explicit MemoStorage(const QString& dbPath = QString());
    ~MemoStorage();

    MemoStorage(const MemoStorage&) = delete;
    MemoStorage& operator=(const MemoStorage&) = delete;

    bool isOpen() const { return m_open; }
    QString dbPath() const { return m_dbPath; }
    static QString defaultPath();
    QString lastError() const { return m_lastError; }

    // 返回新记录 ID，失败返回 -1
    int addMemo(const MemoItem& memo);
    bool updateMemo(const MemoItem& memo);
    bool removeMemo(int id);

    // 按备忘日期排序；keyword 匹配标题/内容；fromDate/toDate 无效时不限制
    QList<MemoItem> query(const QString& keyword = QString(),
                          const QDate& fromDate = QDate(),
                          const QDate& toDate = QDate(),
                          bool newestFirst = true) const;

private:
    QString m_connectionName;
    QString m_dbPath;
    bool m_open = false;
    mutable QString m_lastError;

    bool initSchema();
};

#endif // MEMOSTORAGE_H
