#ifndef MEMODIALOG_H
#define MEMODIALOG_H

#include <QDialog>
#include "MemoStorage.h"

class QLineEdit;
class QCheckBox;
class QDateEdit;
class QComboBox;
class QTableWidget;
class QPlainTextEdit;
class QLabel;
class QPushButton;

/**
 * @brief 备忘录对话框
 *
 * 支持按日期排序、关键字搜索和日期范围筛选
 */
class MemoDialog : public QDialog
{
    Q_OBJECT

public:
    explicit MemoDialog(MemoStorage* storage, QWidget* parent = nullptr);

public slots:
    void refresh();

private slots:
    void onAdd();
    void onEdit();
    void onDelete();
    void onSelectionChanged();
    void onResetFilter();

private:
    MemoStorage* m_storage;
    QLineEdit* m_searchEdit;
    QCheckBox* m_dateFilterCheck;
    QDateEdit* m_fromEdit;
    QDateEdit* m_toEdit;
    QComboBox* m_sortCombo;
    QTableWidget* m_table;
    QPlainTextEdit* m_preview;
    QLabel* m_countLabel;
    QPushButton* m_editButton;
    QPushButton* m_deleteButton;
    QList<MemoItem> m_memos;

    int currentRow() const;
};

#endif // MEMODIALOG_H
