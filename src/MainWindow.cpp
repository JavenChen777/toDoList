#include "MainWindow.h"
#include "ui_MainWindow.h"
#include "AddTaskDialog.h"
#include "SettingsDialog.h"
#include "StatsDialog.h"
#include "HelpDialog.h"
#include "MemoDialog.h"
#include "TaskDelegate.h"
#include "TaskItem.h"
#include <QApplication>
#include <QMessageBox>
#include <QSettings>
#include <QCloseEvent>
#include <QMenu>
#include <QStyle>
#include <QMouseEvent>
#include <QGraphicsDropShadowEffect>
#include <QFile>
#include <QTextStream>
#include <QDateTime>
#include <QStandardPaths>
#include <QDir>
#include <QFileInfo>
#include <algorithm>
#include <memory>

// 简单的日志函数
void logToFile(const QString& message) {
    QString logDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(logDir);
    QFile file(QDir(logDir).filePath("debug.log"));
    if (file.open(QIODevice::Append | QIODevice::Text)) {
        QTextStream out(&file);
        out << QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm:ss") << " - " << message << "\n";
        file.close();
    }
}

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent)
    , ui(new Ui::MainWindow)
    , m_taskModel(new TaskModel(this))
    , m_taskStorage(new TaskStorage())
    , m_memoStorage(new MemoStorage(QSettings("TodoList", "TodoListApp").value("memoPath").toString()))
    , m_apiServer(new ApiServer(this))
    , m_networkApiServer(new NetworkApiServer(this))
    , m_autoShowTimer(new QTimer(this))
    , m_autoHideTimer(new QTimer(this))
    , m_inboxTimer(new QTimer(this))
    , m_saveTimer(new QTimer(this))
    , m_trayIcon(new QSystemTrayIcon(this))
    , m_autoMode(false)
    , m_autoShowInterval(30)
    , m_autoHideDelay(5)
    , m_manualMode(false)
    , m_showCompleted(false)
    , m_isAutoShowing(false)
    , m_closeBehavior(0)
    , m_forceQuit(false)
{
    ui->setupUi(this);
    m_saveTimer->setSingleShot(true);
    m_saveTimer->setInterval(500);
    connect(m_saveTimer, &QTimer::timeout, this, &MainWindow::saveTasks);
    connect(qApp, &QCoreApplication::aboutToQuit, this, &MainWindow::flushPendingSave);
    setupUi();
    setupConnections();
    setupTrayIcon();
    loadSettings();
    loadTasks();
    updateTaskCount();
    connect(m_inboxTimer, &QTimer::timeout, this, &MainWindow::importInbox);
    configureInbox();
    
    // 启动 API 服务器
    if (!m_apiServer->start()) {
        qWarning() << "Failed to start API server";
    }
    
    // 启动网络 API 服务器
    if (!m_networkApiServer->start(8888)) {
        qWarning() << "Failed to start network API server";
    } else {
        qDebug() << "Network API server started successfully";
        qDebug() << "Network API is available locally at:";
        qDebug() << "http://" + m_networkApiServer->serverAddress() + ":8888/api/tasks";
    }
    
    // 安装应用级事件过滤器以捕获所有子控件的事件
    qApp->installEventFilter(this);
    
    // 检查是否应该启动时最小化
    QSettings settings("TodoList", "TodoListApp");
    bool startMinimized = settings.value("startMinimized", false).toBool();
    if (startMinimized) {
        QTimer::singleShot(100, this, [this]() {
            hide();
            m_trayIcon->show();
        });
    }
}

MainWindow::~MainWindow()
{
    if (m_inboxThread) {
        m_inboxThread->wait();
    }
    m_saveTimer->stop();
    if (m_taskStorage->isWritable()) {
        saveTasks();
    }
    saveSettings();
    delete m_memoStorage;
    delete ui;
}

void MainWindow::setupUi()
{
    // 设置窗口标题和图标
    setWindowTitle("✨ 待办便签");
    
    // 应用贴纸风格样式
    applyStickyNoteStyle();
    
    // 隐藏自定义标题栏（使用系统标题栏）
    ui->titleBar->setVisible(false);
    
    // 设置列表视图
    ui->taskListView->setModel(m_taskModel);
    ui->taskListView->setItemDelegate(new TaskDelegate(this));
    ui->taskListView->setEditTriggers(QAbstractItemView::NoEditTriggers);
    ui->taskListView->setSelectionMode(QAbstractItemView::ExtendedSelection); // 支持多选
    ui->taskListView->setContextMenuPolicy(Qt::CustomContextMenu);
    
    // 设置工具栏图标大小
    ui->mainToolBar->setIconSize(QSize(24, 24));
    
    // 默认不显示已完成任务
    m_taskModel->setFilterStatus(TaskItem::Todo);
}

void MainWindow::setupConnections()
{
    // 工具栏动作
    connect(ui->actionAddTask, &QAction::triggered, this, &MainWindow::onAddTask);
    connect(ui->actionViewCompleted, &QAction::triggered, this, &MainWindow::onViewCompleted);
    connect(ui->actionStats, &QAction::triggered, this, &MainWindow::onShowStats);
    connect(ui->actionSettings, &QAction::triggered, this, &MainWindow::onShowSettings);
    connect(ui->actionMemo, &QAction::triggered, this, &MainWindow::onShowMemo);
    connect(ui->actionDeleteTask, &QAction::triggered, this, &MainWindow::onDeleteTask);
    connect(ui->actionHelp, &QAction::triggered, this, &MainWindow::onShowHelp);
    disconnect(ui->actionExit, nullptr, this, nullptr);
    connect(ui->actionExit, &QAction::triggered, this, &MainWindow::quitApplication);
    
    // 列表视图
    connect(ui->taskListView, &QListView::doubleClicked, this, &MainWindow::onTaskDoubleClicked);
    connect(ui->taskListView, &QWidget::customContextMenuRequested, this, &MainWindow::onTaskContextMenu);
    
    // 搜索框
    connect(ui->searchLineEdit, &QLineEdit::textChanged, this, &MainWindow::onSearchTextChanged);
    
    // 过滤按钮
    connect(ui->showAllButton, &QPushButton::clicked, this, &MainWindow::onFilterChanged);
    connect(ui->showTodoButton, &QPushButton::clicked, this, &MainWindow::onFilterChanged);
    connect(ui->showCompletedButton, &QPushButton::clicked, this, &MainWindow::onFilterChanged);
    
    // 定时器
    connect(m_autoShowTimer, &QTimer::timeout, this, &MainWindow::onAutoShowTimer);
    connect(m_autoHideTimer, &QTimer::timeout, this, &MainWindow::onAutoHideTimer);
    
    // 模型信号
    connect(m_taskModel, &TaskModel::taskAdded, this, &MainWindow::updateTaskCount);
    connect(m_taskModel, &TaskModel::taskRemoved, this, &MainWindow::updateTaskCount);
    connect(m_taskModel, &TaskModel::taskUpdated, this, &MainWindow::updateTaskCount);
    connect(m_taskModel, &TaskModel::taskUpdated, this, &MainWindow::scheduleSave);
    
    // API 服务器信号
    connect(m_apiServer, &ApiServer::taskReceived, this, 
        [this](const QString& title, const QString& desc, const QString& cat) {
            onTaskReceivedFromApi(title, desc, cat, 3, QString(), QStringList());
        });
    connect(m_networkApiServer, &NetworkApiServer::taskReceived, this, &MainWindow::onTaskReceivedFromApi);
}

void MainWindow::setupTrayIcon()
{
    // 使用应用程序图标
    QIcon icon = QIcon(":/icon.ico");
    if (icon.isNull()) {
        icon = windowIcon();
    }
    if (icon.isNull()) {
        // 使用系统样式的标准图标
        icon = style()->standardIcon(QStyle::SP_FileDialogListView);
    }
    m_trayIcon->setIcon(icon);
    m_trayIcon->setToolTip("待办事项管理");
    
    m_trayMenu = new QMenu(this);
    m_trayMenu->addAction("显示主窗口", this, &MainWindow::showWindow);
    m_trayMenu->addAction("新建任务", this, &MainWindow::onAddTask);
    m_trayMenu->addSeparator();
    m_trayMenu->addAction("退出", this, &MainWindow::quitApplication);
    
    m_trayIcon->setContextMenu(m_trayMenu);
    connect(m_trayIcon, &QSystemTrayIcon::activated, this, &MainWindow::onTrayIconActivated);
    
    m_trayIcon->show();
}

void MainWindow::loadTasks()
{
    QList<TaskItem> tasks = m_taskModel->tasks(); // 保留当前数据
    
    if (!m_taskStorage->loadTasksSafe(tasks)) {
        // 加载失败，尝试从备份恢复
        QString errorMsg = m_taskStorage->lastError();
        
        if (m_taskStorage->hasBackup()) {
            QMessageBox::StandardButton reply = QMessageBox::question(this, 
                "加载错误",
                QString("加载任务文件失败: %1\n\n检测到备份文件，是否尝试从备份恢复？").arg(errorMsg),
                QMessageBox::Yes | QMessageBox::No);
            
            if (reply == QMessageBox::Yes) {
                QList<TaskItem> backupTasks = m_taskStorage->loadFromBackup();
                if (!m_taskStorage->lastError().isEmpty()) {
                    QMessageBox::critical(this, "恢复失败",
                        QString("从备份恢复失败: %1\n\n当前数据未被修改。").arg(m_taskStorage->lastError()));
                } else {
                    // 成功从备份加载
                    tasks = backupTasks;
                    m_taskModel->setTasks(tasks);
                    
                    // 立即保存，修复损坏的文件
                    if (m_taskStorage->saveTasks(tasks)) {
                        QMessageBox::information(this, "恢复成功",
                            QString("已成功从备份恢复 %1 个任务。").arg(tasks.size()));
                    }
                    return;
                }
            }
        } else {
            QMessageBox::warning(this, "加载错误",
                QString("加载任务文件失败: %1\n\n未找到备份文件。当前数据未被修改。").arg(errorMsg));
        }
    } else {
        // 成功加载
        m_taskModel->setTasks(tasks);
    }
}

void MainWindow::saveTasks()
{
    m_saveTimer->stop();
    // 窗口隐藏时（托盘/API 触发）弹出模态框会让程序看起来卡死，改为日志和托盘提示
    const bool canPrompt = isVisible();
    if (!m_taskStorage->isWritable()) {
        logToFile("Saving paused: task data has not been recovered.");
        if (canPrompt) {
            QMessageBox::warning(this, "保存已暂停", "任务数据尚未恢复，当前修改无法保存。请恢复备份后再操作。");
        } else if (m_trayIcon->isVisible()) {
            m_trayIcon->showMessage("保存已暂停", "任务数据尚未恢复，当前修改无法保存。",
                                   QSystemTrayIcon::Warning, 5000);
        }
        return;
    }
    if (!m_taskStorage->saveTasks(m_taskModel->tasks())) {
        logToFile("Save failed: " + m_taskStorage->lastError());
        if (canPrompt) {
            QMessageBox::warning(this, "保存错误",
                QString("保存任务时出错: %1").arg(m_taskStorage->lastError()));
        } else if (m_trayIcon->isVisible()) {
            m_trayIcon->showMessage("保存错误", m_taskStorage->lastError(),
                                   QSystemTrayIcon::Warning, 5000);
        }
    }
}

void MainWindow::scheduleSave()
{
    // 同步写盘（含 fsync）可能很慢，合并连续修改并移出当前事件处理
    m_saveTimer->start();
}

void MainWindow::flushPendingSave()
{
    if (m_saveTimer->isActive()) {
        saveTasks();
    }
}

int MainWindow::nextTaskId() const
{
    int nextId = m_taskStorage->getNextId();
    for (const TaskItem& task : m_taskModel->tasks()) {
        nextId = qMax(nextId, task.id() + 1);
    }
    return nextId;
}

void MainWindow::loadSettings()
{
    QSettings settings("TodoList", "TodoListApp");
    
    m_autoMode = settings.value("autoMode", false).toBool();
    m_autoShowInterval = settings.value("autoShowInterval", 30).toInt();
    m_autoHideDelay = settings.value("autoHideDelay", 5).toInt();
    m_closeBehavior = settings.value("closeBehavior", 0).toInt();
    
    logToFile(QString("Settings loaded - autoMode: %1, interval: %2 min, delay: %3 sec")
        .arg(m_autoMode).arg(m_autoShowInterval).arg(m_autoHideDelay));
    bool darkMode = settings.value("darkMode", false).toBool();
    
    QString dataPath = settings.value("dataPath", m_taskStorage->filePath()).toString();
    m_taskStorage->setFilePath(dataPath);
    
    applyTheme(darkMode);
    
    if (m_autoMode) {
        startAutoMode();
    }
    
    // 恢复窗口位置和大小
    restoreGeometry(settings.value("geometry").toByteArray());
    restoreState(settings.value("windowState").toByteArray());
}

void MainWindow::saveSettings()
{
    QSettings settings("TodoList", "TodoListApp");
    
    settings.setValue("geometry", saveGeometry());
    settings.setValue("windowState", saveState());
    settings.setValue("closeBehavior", m_closeBehavior);
}

void MainWindow::onAddTask()
{
    AddTaskDialog dialog(this);
    if (dialog.exec() == QDialog::Accepted) {
        TaskItem task = dialog.getTask();
        task.setId(nextTaskId());
        m_taskModel->addTask(task);
        scheduleSave();
    }
}

void MainWindow::onViewCompleted()
{
    m_showCompleted = !m_showCompleted;
    
    if (m_showCompleted) {
        m_taskModel->setFilterStatus(TaskItem::Completed);
        ui->actionViewCompleted->setText("查看待办");
    } else {
        m_taskModel->clearFilter();
        ui->actionViewCompleted->setText("查看已完成");
    }
}

void MainWindow::onShowStats()
{
    StatsDialog dialog(m_taskModel->tasks(), this);
    dialog.exec();
}

void MainWindow::onShowSettings()
{
    SettingsDialog dialog(this);
    
    // 传递当前设置
    dialog.setAutoMode(m_autoMode);
    dialog.setAutoShowInterval(m_autoShowInterval);
    dialog.setAutoHideDelay(m_autoHideDelay);
    
    if (dialog.exec() == QDialog::Accepted) {
        onSettingsChanged();
    }
}

void MainWindow::onShowMemo()
{
    MemoDialog dialog(m_memoStorage, this);
    dialog.exec();
}

void MainWindow::onTaskContextMenu(const QPoint& pos)
{
    QModelIndex index = ui->taskListView->indexAt(pos);
    if (!index.isValid())
        return;

    if (!ui->taskListView->selectionModel()->isSelected(index)) {
        ui->taskListView->setCurrentIndex(index);
    }

    QMenu menu(this);
    QAction* addMemoAction = menu.addAction("添加到备忘录");
    if (menu.exec(ui->taskListView->viewport()->mapToGlobal(pos)) != addMemoAction)
        return;

    int added = 0;
    QString lastError;
    for (const QModelIndex& idx : ui->taskListView->selectionModel()->selectedIndexes()) {
        TaskItem task = m_taskModel->getTask(idx.row());
        MemoItem memo;
        memo.title = task.title();
        memo.sourceTaskId = task.id();
        memo.memoDate = QDateTime::currentDateTime();

        QStringList lines;
        if (!task.description().isEmpty())
            lines << task.description();
        if (!task.category().isEmpty())
            lines << QString("分类: %1").arg(task.category());
        if (task.dueDate().isValid())
            lines << QString("截止: %1").arg(task.dueDate().toString("yyyy-MM-dd HH:mm"));
        if (!task.tags().isEmpty())
            lines << QString("标签: %1").arg(task.tags().join(", "));
        memo.content = lines.join("\n");

        if (m_memoStorage->addMemo(memo) >= 0) {
            ++added;
        } else {
            lastError = m_memoStorage->lastError();
        }
    }

    if (!lastError.isEmpty()) {
        QMessageBox::warning(this, "备忘录", "添加失败: " + lastError);
    } else {
        ui->statusBar->showMessage(QString("已添加 %1 条到备忘录").arg(added), 3000);
    }
}

void MainWindow::onTaskDoubleClicked(const QModelIndex& index)
{
    if (!index.isValid())
        return;
    
    // 用户点击后进入手动模式，取消自动隐藏
    if (m_autoHideTimer->isActive()) {
        m_autoHideTimer->stop();
        m_manualMode = true;
    }
    
    TaskItem task = m_taskModel->getTask(index.row());
    
    AddTaskDialog dialog(this);
    dialog.setTask(task);
    dialog.setWindowTitle("编辑任务");
    
    if (dialog.exec() == QDialog::Accepted) {
        TaskItem updatedTask = dialog.getTask();
        updatedTask.setId(task.id());
        updatedTask.setCreatedAt(task.createdAt());
        
        m_taskModel->updateTask(index.row(), updatedTask);
    }
}

void MainWindow::onDeleteTask()
{
    QModelIndexList selectedIndexes = ui->taskListView->selectionModel()->selectedIndexes();
    if (selectedIndexes.isEmpty())
        return;
    
    // 获取选中的任务数量
    int count = selectedIndexes.count();
    
    QString message;
    if (count == 1) {
        TaskItem task = m_taskModel->getTask(selectedIndexes.first().row());
        message = QString("确定要删除任务 \"%1\" 吗？").arg(task.title());
    } else {
        message = QString("确定要删除选中的 %1 个任务吗？").arg(count);
    }
    
    QMessageBox::StandardButton reply = QMessageBox::question(this, "确认删除",
        message, QMessageBox::Yes | QMessageBox::No);
    
    if (reply == QMessageBox::Yes) {
        // 从后往前删除，避免索引变化问题
        QList<int> rows;
        for (const QModelIndex& index : selectedIndexes) {
            rows.append(index.row());
        }
        
        // 排序并去重
        std::sort(rows.begin(), rows.end(), std::greater<int>());
        rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
        
        // 删除任务
        for (int row : rows) {
            m_taskModel->removeTask(row);
        }
        
        scheduleSave();
    }
}

void MainWindow::onToggleTaskStatus()
{
    QModelIndex index = ui->taskListView->currentIndex();
    if (!index.isValid())
        return;
    
    TaskItem task = m_taskModel->getTask(index.row());
    
    if (task.status() == TaskItem::Todo) {
        task.markAsCompleted();
    } else {
        task.markAsTodo();
    }
    
    m_taskModel->updateTask(index.row(), task);
}

void MainWindow::onSearchTextChanged(const QString& text)
{
    m_taskModel->setSearchText(text);
}

void MainWindow::onFilterChanged()
{
    QPushButton* button = qobject_cast<QPushButton*>(sender());
    if (!button)
        return;
    
    if (button == ui->showAllButton) {
        m_taskModel->clearFilter();
    } else if (button == ui->showTodoButton) {
        m_taskModel->setFilterStatus(TaskItem::Todo);
    } else if (button == ui->showCompletedButton) {
        m_taskModel->setFilterStatus(TaskItem::Completed);
    }
}

void MainWindow::onAutoShowTimer()
{
    logToFile(QString("onAutoShowTimer called - m_manualMode: %1, isVisible: %2")
        .arg(m_manualMode).arg(isVisible()));
    
    if (!m_manualMode && !isVisible() && !qApp->activeModalWidget()) {
        // 只有在窗口隐藏且没有模态对话框时才自动显示
        logToFile("Auto showing window");
        
        // 标记正在自动显示
        m_isAutoShowing = true;
        
        // 自动显示时置顶
        setWindowFlags(windowFlags() | Qt::WindowStaysOnTopHint);
        showWindow();
        qDebug() << "Starting auto hide timer for" << m_autoHideDelay << "seconds";
        m_autoHideTimer->start(m_autoHideDelay * 1000);
        
        // 延迟一小段时间后清除自动显示标志，给窗口显示和焦点事件时间完成
        QTimer::singleShot(200, this, [this]() {
            m_isAutoShowing = false;
            qDebug() << "Auto showing flag cleared";
        });
    } else {
        qDebug() << "Auto show timer triggered but skipped - m_manualMode:" << m_manualMode << "isVisible:" << isVisible();
    }
}

void MainWindow::onAutoHideTimer()
{
    qDebug() << "Auto hide timer triggered, m_manualMode =" << m_manualMode;
    // 隐藏主窗口会连带隐藏其子模态对话框，导致界面被不可见的对话框阻塞而无响应
    if (qApp->activeModalWidget()) {
        m_autoHideTimer->stop();
        return;
    }
    if (!m_manualMode) {
        qDebug() << "Hiding window";
        hideWindow();
    } else {
        qDebug() << "Not hiding - manual mode";
    }
    // 无论是否手动模式，都重置状态，为下一次自动显示做准备
    m_manualMode = false;
    m_autoHideTimer->stop();
}

void MainWindow::onTrayIconActivated(QSystemTrayIcon::ActivationReason reason)
{
    if (reason == QSystemTrayIcon::DoubleClick) {
        showWindow();
    }
}

void MainWindow::onSettingsChanged()
{
    QSettings settings("TodoList", "TodoListApp");
    
    m_autoMode = settings.value("autoMode", false).toBool();
    m_autoShowInterval = settings.value("autoShowInterval", 30).toInt();
    m_autoHideDelay = settings.value("autoHideDelay", 5).toInt();
    bool darkMode = settings.value("darkMode", false).toBool();
    
    QString dataPath = settings.value("dataPath").toString();
    if (!dataPath.isEmpty() && dataPath != m_taskStorage->filePath()) {
        flushPendingSave();
        m_taskStorage->setFilePath(dataPath);
        loadTasks();
    }
    
    QString memoPath = settings.value("memoPath").toString().trimmed();
    if (memoPath.isEmpty()) {
        memoPath = MemoStorage::defaultPath();
    }
    if (QDir::cleanPath(QDir::fromNativeSeparators(memoPath)) != QDir::cleanPath(m_memoStorage->dbPath())) {
        const QString oldPath = m_memoStorage->dbPath();
        delete m_memoStorage; // 关闭连接，使 WAL 内容合并回主库
        m_memoStorage = nullptr;
        // 新位置没有数据库时，复制旧库过去（旧文件保留）
        if (!QFile::exists(memoPath) && QFile::exists(oldPath)) {
            QDir().mkpath(QFileInfo(memoPath).absolutePath());
            if (!QFile::copy(oldPath, memoPath)) {
                QMessageBox::warning(this, "备忘录", "复制原备忘录数据库到新位置失败，将使用新的空数据库。");
            }
        }
        m_memoStorage = new MemoStorage(memoPath);
        if (!m_memoStorage->isOpen()) {
            QMessageBox::warning(this, "备忘录", "新位置的数据库打开失败: " + m_memoStorage->lastError());
        }
    }
    
    applyTheme(darkMode);
    
    if (m_autoMode) {
        startAutoMode();
    } else {
        stopAutoMode();
    }
    configureInbox();
}

void MainWindow::configureInbox()
{
    QSettings settings("TodoList", "TodoListApp");
    QString path = settings.value("inboxPath").toString().trimmed();
    if (m_inboxPath != path) {
        m_inboxPath = path;
        m_inboxImporter = InboxImporter();
        m_inboxErrorTimes.clear();
        ++m_inboxGeneration;
    }
    m_inboxTimer->stop();
    if (!m_inboxPath.isEmpty()) {
        m_inboxTimer->start(30000);
        QTimer::singleShot(0, this, &MainWindow::importInbox);
    }
}

void MainWindow::importInbox()
{
    if (m_inboxPath.isEmpty() || m_inboxThread) {
        return;
    }
    if (!m_taskStorage->isWritable()) {
        QList<TaskItem> tasks = m_taskModel->tasks();
        reportInboxResult(m_inboxImporter.importDirectory(m_inboxPath, *m_taskStorage, tasks), tasks);
        return;
    }
    // 文件读取放到后台线程，避免大量待导入文件时界面无响应
    const quint64 generation = m_inboxGeneration;
    QThread* thread = QThread::create([this, generation, importer = m_inboxImporter,
                                       path = m_inboxPath, known = m_taskStorage->importedIds()]() {
        auto scan = std::make_shared<InboxImporter::Scan>(importer.scan(path, known));
        QMetaObject::invokeMethod(this, [this, scan, generation]() {
            onInboxScanned(*scan, generation);
        }, Qt::QueuedConnection);
    });
    thread->setParent(this);
    m_inboxThread = thread;
    thread->start();
}

void MainWindow::onInboxScanned(const InboxImporter::Scan& scan, quint64 generation)
{
    if (m_inboxThread) {
        m_inboxThread->wait();
        m_inboxThread->deleteLater();
        m_inboxThread = nullptr;
    }
    if (generation != m_inboxGeneration || m_inboxPath.isEmpty()) {
        QTimer::singleShot(0, this, &MainWindow::importInbox);
        return;
    }
    // 导入使用存储中的 nextId 和任务列表，需先落盘挂起的修改
    flushPendingSave();
    QList<TaskItem> tasks = m_taskModel->tasks();
    reportInboxResult(m_inboxImporter.commit(scan, *m_taskStorage, tasks), tasks);
}

void MainWindow::reportInboxResult(const InboxImporter::Result& result, const QList<TaskItem>& tasks)
{
    qint64 now = QDateTime::currentSecsSinceEpoch();
    for (const QString& error : result.errors) {
        if (!m_inboxErrorTimes.contains(error) || now - m_inboxErrorTimes.value(error) >= 3600) {
            logToFile("Inbox: " + error);
            if (m_inboxErrorTimes.size() >= 512) {
                m_inboxErrorTimes.erase(m_inboxErrorTimes.begin());
            }
            m_inboxErrorTimes.insert(error, now);
        }
    }
    if (result.added > 0) {
        m_taskModel->setTasks(tasks);
        updateTaskCount();
        logToFile(QString("Inbox: imported %1 tasks.").arg(result.added));
        if (m_trayIcon->isVisible()) {
            m_trayIcon->showMessage("远程待办", QString("已导入 %1 条待办").arg(result.added),
                                   QSystemTrayIcon::Information, 3000);
        }
    }
}

void MainWindow::startAutoMode()
{
    m_autoShowTimer->start(m_autoShowInterval * 60 * 1000);
    m_manualMode = false;
    logToFile(QString("Auto mode started, timer interval: %1 ms").arg(m_autoShowInterval * 60 * 1000));
}

void MainWindow::stopAutoMode()
{
    m_autoShowTimer->stop();
    m_autoHideTimer->stop();
}

void MainWindow::showWindow()
{
    show();
    raise();
    activateWindow();
    // 如果是最小化状态，恢复窗口
    if (isMinimized()) {
        showNormal();
    }
    // 确保窗口在屏幕上可见
    setFocus();
}

void MainWindow::hideWindow()
{
    hide();
}

void MainWindow::quitApplication()
{
    m_forceQuit = true;
    qApp->quit();
}

void MainWindow::updateTaskCount()
{
    int total = m_taskModel->tasks().count();
    int completed = m_taskModel->completedCount();
    int todo = m_taskModel->todoCount();
    
    QString status = QString("总计: %1 | 待办: %2 | 已完成: %3").arg(total).arg(todo).arg(completed);
    ui->statusBar->showMessage(status);
}

void MainWindow::applyTheme(bool darkMode)
{
    // 贴纸风格不使用深色主题，保持明亮贴纸效果
    Q_UNUSED(darkMode);
}

void MainWindow::applyStickyNoteStyle()
{
    // 贴纸便签风格 CSS - 保留系统边框
    QString stickyStyle = R"(
        QMainWindow {
            background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                stop:0 #FFF9E6, stop:1 #FFF3CC);
        }
        
        QWidget#centralwidget {
            background: transparent;
        }
        
        QMenuBar {
            background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                stop:0 #FFEB99, stop:1 #FFE680);
            color: #5D4E37;
            font-weight: bold;
            border-bottom: 1px solid #FFD54F;
            padding: 2px;
        }
        
        QMenuBar::item {
            background: transparent;
            padding: 4px 12px;
            border-radius: 4px;
        }
        
        QMenuBar::item:selected {
            background: rgba(255, 235, 153, 180);
        }
        
        QMenuBar::item:pressed {
            background: #FFE082;
        }
        
        QMenu {
            background: #FFF9E6;
            border: 2px solid #FFD54F;
            border-radius: 8px;
            padding: 5px;
        }
        
        QMenu::item {
            padding: 8px 30px;
            border-radius: 4px;
            color: #5D4E37;
        }
        
        QMenu::item:selected {
            background: #FFE082;
        }
        
        QToolBar {
            background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                stop:0 #FFEB99, stop:1 #FFE680);
            border: none;
            border-bottom: 2px solid #FFD54F;
            padding: 8px;
            spacing: 8px;
        }
        
        QToolButton {
            background: rgba(255, 255, 255, 120);
            border: 2px solid #FFD54F;
            border-radius: 8px;
            padding: 8px 15px;
            color: #5D4E37;
            font-weight: bold;
            font-size: 13px;
        }
        
        QToolButton:hover {
            background: rgba(255, 255, 255, 200);
            border: 2px solid #FFC107;
        }
        
        QToolButton:pressed {
            background: #FFE082;
        }
        
        QLineEdit {
            background: white;
            border: 2px solid #FFD54F;
            border-radius: 10px;
            padding: 8px 15px;
            font-size: 13px;
            color: #333;
        }
        
        QLineEdit:focus {
            border: 2px solid #FFC107;
            background: #FFFEF7;
        }
        
        QPushButton {
            background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                stop:0 #FFE082, stop:1 #FFD54F);
            border: 2px solid #FFC107;
            border-radius: 10px;
            padding: 8px 18px;
            color: #5D4E37;
            font-weight: bold;
            font-size: 12px;
        }
        
        QPushButton:hover {
            background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                stop:0 #FFEB99, stop:1 #FFE082);
            border: 2px solid #FF9800;
        }
        
        QPushButton:pressed {
            background: #FFD54F;
        }
        
        QListView {
            background: rgba(255, 255, 255, 220);
            border: 2px solid #FFE082;
            border-radius: 12px;
            padding: 8px;
            outline: none;
        }
        
        QListView::item {
            border-radius: 10px;
            padding: 5px;
            margin: 3px;
        }
        
        QListView::item:selected {
            background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                stop:0 #FFE082, stop:1 #FFD54F);
            border: 2px solid #FFC107;
        }
        
        QListView::item:hover {
            background: rgba(255, 235, 153, 120);
        }
        
        QStatusBar {
            background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                stop:0 #FFEB99, stop:1 #FFE680);
            border: none;
            border-top: 2px solid #FFD54F;
            color: #5D4E37;
            font-weight: bold;
            padding: 6px;
        }
    )";
    
    setStyleSheet(stickyStyle);
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    if (m_forceQuit || !m_trayIcon->isVisible()) {
        event->accept();
        return;
    }

    if (m_closeBehavior == 0) {
        QMessageBox msgBox(this);
        msgBox.setWindowTitle("关闭窗口");
        msgBox.setText("点击关闭按钮时，你希望怎么处理？");
        msgBox.setInformativeText("这个选择会保存，之后会按同样方式执行。");

        QPushButton* minimizeButton = msgBox.addButton("最小化到托盘", QMessageBox::AcceptRole);
        QPushButton* exitButton = msgBox.addButton("直接退出", QMessageBox::DestructiveRole);
        msgBox.addButton(QMessageBox::Cancel);
        msgBox.setDefaultButton(minimizeButton);
        msgBox.exec();

        if (msgBox.clickedButton() == nullptr || msgBox.standardButton(msgBox.clickedButton()) == QMessageBox::Cancel) {
            event->ignore();
            return;
        }

        if (msgBox.clickedButton() == exitButton) {
            m_closeBehavior = 1;
        } else {
            m_closeBehavior = 2;
        }

        QSettings settings("TodoList", "TodoListApp");
        settings.setValue("closeBehavior", m_closeBehavior);
    }

    if (m_closeBehavior == 2) {
        hide();
        event->ignore();
        
        // 重置手动模式标志，允许下次自动弹出
        m_manualMode = false;
        m_autoHideTimer->stop();
        logToFile("Window closed to tray, manual mode reset");
        return;
    }

    event->accept();
}

void MainWindow::changeEvent(QEvent* event)
{
    if (event->type() == QEvent::WindowStateChange) {
        if (isMinimized() && m_trayIcon->isVisible() && !qApp->activeModalWidget()) {
            hide();
            event->ignore();
            
            // 重置手动模式标志，允许下次自动弹出
            m_manualMode = false;
            m_autoHideTimer->stop();
            logToFile("Window minimized to tray, manual mode reset");
            return;
        }
    }
    QMainWindow::changeEvent(event);
}

bool MainWindow::eventFilter(QObject* obj, QEvent* event)
{
    // 只处理属于这个窗口或其子控件的事件
    QWidget* widget = qobject_cast<QWidget*>(obj);
    if (!widget || !widget->window() || widget->window() != this) {
        return QObject::eventFilter(obj, event);
    }
    
    // 检测用户交互事件（鼠标点击、键盘输入等）
    if (m_autoMode && !m_manualMode && !m_isAutoShowing && isVisible()) {
        if (event->type() == QEvent::MouseButtonPress ||
            event->type() == QEvent::KeyPress ||
            event->type() == QEvent::Wheel) {
            
            qDebug() << "User interaction detected on" << obj->metaObject()->className() << ", entering manual mode";
            // 用户开始操作，进入手动模式
            m_manualMode = true;
            m_autoHideTimer->stop();
            
            // 在事件过滤器内重建原生窗口会打断当前鼠标/键盘事件，需延后执行
            if (windowFlags() & Qt::WindowStaysOnTopHint) {
                QTimer::singleShot(0, this, [this]() {
                    if (!isVisible() || qApp->activeModalWidget()) {
                        return;
                    }
                    setWindowFlags(windowFlags() & ~Qt::WindowStaysOnTopHint);
                    show();
                });
            }
        }
    }
    return QObject::eventFilter(obj, event);
}

void MainWindow::onShowHelp()
{
    HelpDialog dialog(this);
    dialog.exec();
}

void MainWindow::onTaskReceivedFromApi(const QString& title, const QString& description, const QString& category, int priority, const QString& dueDate, const QStringList& tags)
{
    // 创建新任务
    TaskItem task;
    task.setId(nextTaskId());
    task.setTitle(title);
    task.setDescription(description);
    task.setCategory(category);
    task.setStatus(TaskItem::Todo);
    task.setPriority(priority > 0 && priority <= 5 ? priority : 3); // 验证优先级范围
    task.setCreatedAt(QDateTime::currentDateTime());
    
    // 设置截止日期（如果提供）
    if (!dueDate.isEmpty()) {
        QDateTime dt = QDateTime::fromString(dueDate, Qt::ISODate);
        if (dt.isValid()) {
            task.setDueDate(dt);
        }
    }
    
    // 设置标签（如果提供）
    if (!tags.isEmpty()) {
        task.setTags(tags);
    }
    
    // 添加到模型
    m_taskModel->addTask(task);
    
    scheduleSave();
    
    // 显示通知
    if (m_trayIcon->isVisible()) {
        m_trayIcon->showMessage(
            "新任务", 
            QString("已添加: %1").arg(title),
            QSystemTrayIcon::Information,
            3000
        );
    }
}
