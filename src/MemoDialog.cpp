#include "MemoDialog.h"
#include <QLineEdit>
#include <QCheckBox>
#include <QDateEdit>
#include <QDateTimeEdit>
#include <QComboBox>
#include <QTableWidget>
#include <QHeaderView>
#include <QPlainTextEdit>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QDialogButtonBox>
#include <QMessageBox>
#include <QSplitter>

namespace {

bool editMemo(QWidget* parent, MemoItem& memo, const QString& windowTitle)
{
    QDialog dlg(parent);
    dlg.setWindowTitle(windowTitle);
    dlg.setMinimumWidth(420);

    auto* titleEdit = new QLineEdit(memo.title);
    titleEdit->setPlaceholderText("标题");
    auto* dateEdit = new QDateTimeEdit(memo.memoDate.isValid() ? memo.memoDate : QDateTime::currentDateTime());
    dateEdit->setDisplayFormat("yyyy-MM-dd HH:mm");
    dateEdit->setCalendarPopup(true);
    auto* contentEdit = new QPlainTextEdit(memo.content);
    contentEdit->setPlaceholderText("内容");
    contentEdit->setMinimumHeight(160);

    auto* form = new QFormLayout;
    form->addRow("标题", titleEdit);
    form->addRow("日期", dateEdit);
    form->addRow("内容", contentEdit);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText("保存");
    buttons->button(QDialogButtonBox::Cancel)->setText("取消");

    auto* layout = new QVBoxLayout(&dlg);
    layout->addLayout(form);
    layout->addWidget(buttons);

    QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, [&]() {
        if (titleEdit->text().trimmed().isEmpty()) {
            QMessageBox::warning(&dlg, "提示", "标题不能为空");
            return;
        }
        dlg.accept();
    });

    if (dlg.exec() != QDialog::Accepted) {
        return false;
    }
    memo.title = titleEdit->text().trimmed();
    memo.content = contentEdit->toPlainText();
    memo.memoDate = dateEdit->dateTime();
    return true;
}

} // namespace

MemoDialog::MemoDialog(MemoStorage* storage, QWidget* parent)
    : QDialog(parent)
    , m_storage(storage)
{
    setWindowTitle("📒 备忘录");
    resize(640, 560);

    m_searchEdit = new QLineEdit;
    m_searchEdit->setPlaceholderText("搜索标题或内容...");
    m_searchEdit->setClearButtonEnabled(true);

    m_dateFilterCheck = new QCheckBox("按日期筛选");
    m_fromEdit = new QDateEdit(QDate::currentDate().addMonths(-1));
    m_toEdit = new QDateEdit(QDate::currentDate());
    for (QDateEdit* e : {m_fromEdit, m_toEdit}) {
        e->setDisplayFormat("yyyy-MM-dd");
        e->setCalendarPopup(true);
        e->setEnabled(false);
    }

    m_sortCombo = new QComboBox;
    m_sortCombo->addItem("日期：最新优先", true);
    m_sortCombo->addItem("日期：最早优先", false);

    auto* resetButton = new QPushButton("重置");

    auto* filterRow = new QHBoxLayout;
    filterRow->addWidget(m_dateFilterCheck);
    filterRow->addWidget(m_fromEdit);
    filterRow->addWidget(new QLabel("至"));
    filterRow->addWidget(m_toEdit);
    filterRow->addStretch();
    filterRow->addWidget(m_sortCombo);
    filterRow->addWidget(resetButton);

    m_table = new QTableWidget(0, 3);
    m_table->setHorizontalHeaderLabels({"日期", "标题", "内容"});
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->verticalHeader()->setVisible(false);
    m_table->setAlternatingRowColors(true);
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Interactive);
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->setColumnWidth(1, 180);

    m_preview = new QPlainTextEdit;
    m_preview->setReadOnly(true);
    m_preview->setPlaceholderText("选择一条备忘录查看详情");

    auto* splitter = new QSplitter(Qt::Vertical);
    splitter->addWidget(m_table);
    splitter->addWidget(m_preview);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 1);

    auto* addButton = new QPushButton("新建");
    m_editButton = new QPushButton("编辑");
    m_deleteButton = new QPushButton("删除");
    auto* closeButton = new QPushButton("关闭");
    m_countLabel = new QLabel;

    auto* bottomRow = new QHBoxLayout;
    bottomRow->addWidget(m_countLabel);
    bottomRow->addStretch();
    bottomRow->addWidget(addButton);
    bottomRow->addWidget(m_editButton);
    bottomRow->addWidget(m_deleteButton);
    bottomRow->addWidget(closeButton);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(m_searchEdit);
    layout->addLayout(filterRow);
    layout->addWidget(splitter, 1);
    layout->addLayout(bottomRow);

    connect(m_searchEdit, &QLineEdit::textChanged, this, &MemoDialog::refresh);
    connect(m_dateFilterCheck, &QCheckBox::toggled, this, [this](bool on) {
        m_fromEdit->setEnabled(on);
        m_toEdit->setEnabled(on);
        refresh();
    });
    connect(m_fromEdit, &QDateEdit::dateChanged, this, &MemoDialog::refresh);
    connect(m_toEdit, &QDateEdit::dateChanged, this, &MemoDialog::refresh);
    connect(m_sortCombo, &QComboBox::currentIndexChanged, this, &MemoDialog::refresh);
    connect(resetButton, &QPushButton::clicked, this, &MemoDialog::onResetFilter);
    connect(addButton, &QPushButton::clicked, this, &MemoDialog::onAdd);
    connect(m_editButton, &QPushButton::clicked, this, &MemoDialog::onEdit);
    connect(m_deleteButton, &QPushButton::clicked, this, &MemoDialog::onDelete);
    connect(closeButton, &QPushButton::clicked, this, &QDialog::accept);
    connect(m_table, &QTableWidget::itemSelectionChanged, this, &MemoDialog::onSelectionChanged);
    connect(m_table, &QTableWidget::cellDoubleClicked, this, &MemoDialog::onEdit);

    if (!m_storage || !m_storage->isOpen()) {
        QMessageBox::warning(this, "备忘录",
            "备忘录数据库打开失败：" + (m_storage ? m_storage->lastError() : QString()));
    }
    refresh();
}

int MemoDialog::currentRow() const
{
    const int row = m_table->currentRow();
    return (row >= 0 && row < m_memos.size()) ? row : -1;
}

void MemoDialog::refresh()
{
    int selectedId = 0;
    if (currentRow() >= 0) {
        selectedId = m_memos.at(currentRow()).id;
    }

    QDate from, to;
    if (m_dateFilterCheck->isChecked()) {
        from = m_fromEdit->date();
        to = m_toEdit->date();
        if (from > to) {
            std::swap(from, to);
        }
    }

    m_memos = m_storage->query(m_searchEdit->text(), from, to, m_sortCombo->currentData().toBool());

    m_table->setRowCount(0);
    m_table->setRowCount(m_memos.size());
    int restoreRow = -1;
    for (int i = 0; i < m_memos.size(); ++i) {
        const MemoItem& m = m_memos.at(i);
        QString snippet = m.content.simplified();
        if (snippet.size() > 60) {
            snippet = snippet.left(60) + "…";
        }
        m_table->setItem(i, 0, new QTableWidgetItem(m.memoDate.toString("yyyy-MM-dd HH:mm")));
        m_table->setItem(i, 1, new QTableWidgetItem(m.title));
        m_table->setItem(i, 2, new QTableWidgetItem(snippet));
        if (m.id == selectedId) {
            restoreRow = i;
        }
    }
    if (restoreRow >= 0) {
        m_table->selectRow(restoreRow);
    }
    m_countLabel->setText(QString("共 %1 条").arg(m_memos.size()));
    onSelectionChanged();
}

void MemoDialog::onSelectionChanged()
{
    const int row = currentRow();
    const bool has = row >= 0 && !m_table->selectedItems().isEmpty();
    m_editButton->setEnabled(has);
    m_deleteButton->setEnabled(has);
    m_preview->setPlainText(has ? m_memos.at(row).content : QString());
}

void MemoDialog::onResetFilter()
{
    m_searchEdit->clear();
    m_dateFilterCheck->setChecked(false);
    m_sortCombo->setCurrentIndex(0);
    refresh();
}

void MemoDialog::onAdd()
{
    MemoItem memo;
    memo.memoDate = QDateTime::currentDateTime();
    if (!editMemo(this, memo, "新建备忘录")) {
        return;
    }
    if (m_storage->addMemo(memo) < 0) {
        QMessageBox::warning(this, "保存失败", m_storage->lastError());
        return;
    }
    refresh();
}

void MemoDialog::onEdit()
{
    const int row = currentRow();
    if (row < 0) {
        return;
    }
    MemoItem memo = m_memos.at(row);
    if (!editMemo(this, memo, "编辑备忘录")) {
        return;
    }
    if (!m_storage->updateMemo(memo)) {
        QMessageBox::warning(this, "保存失败", m_storage->lastError());
        return;
    }
    refresh();
}

void MemoDialog::onDelete()
{
    const int row = currentRow();
    if (row < 0) {
        return;
    }
    const MemoItem& memo = m_memos.at(row);
    if (QMessageBox::question(this, "确认删除",
            QString("确定要删除备忘录 \"%1\" 吗？").arg(memo.title)) != QMessageBox::Yes) {
        return;
    }
    if (!m_storage->removeMemo(memo.id)) {
        QMessageBox::warning(this, "删除失败", m_storage->lastError());
        return;
    }
    refresh();
}
