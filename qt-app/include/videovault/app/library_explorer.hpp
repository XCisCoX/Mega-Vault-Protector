#pragma once

#include "videovault/app/glass.hpp"
#include "videovault/app/icons.hpp"
#include "videovault/app/main_window.hpp"
#include "videovault/app/tag_filter_button.hpp"
#include "videovault/app/theme.hpp"
#include "videovault/core/vault.hpp"

#include <QApplication>
#include <QAction>
#include <QButtonGroup>
#include <QComboBox>
#include <QListWidget>
#include <QPointer>
#include <QFrame>
#include <QGridLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPainter>
#include <QTimer>
#include <QPushButton>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QScrollBar>
#include <QTabBar>
#include <QMenu>
#include <QToolButton>
#include <QTreeWidget>
#include <algorithm>

namespace videovault::app {

// The two chrome layouts share the same gallery, commands and vault session.
// Navigation state lives only as long as this unlocked session.
class LibraryExplorer final : public QObject {
    using Id = std::int64_t;
    struct Place {
        Id folder = 0;
        QString network, path, title;
        bool operator==(const Place&) const = default;
    };
    struct Tab : Place {
        QVector<Place> back, forward;
        QString query;
        QStringList tags;
        int view = 0;
    };
    MainWindow& w;
    QWidget* page;
    QWidget* preview;
    class TitleTabs final : public QTabBar {
    public:
        using QTabBar::QTabBar;
        void fit(int room) {
            const int next = std::clamp(room / std::max(count(), 1), 56, 184);
            if (next == tabWidth) return;
            tabWidth = next;
            // Recompute Qt's cached tab rectangles after the available width changes.
            QEvent change(QEvent::StyleChange);
            QTabBar::changeEvent(&change);
            updateGeometry();
        }
    protected:
        QSize tabSizeHint(int index) const override {
            auto size = QTabBar::tabSizeHint(index);
            size.setWidth(std::min(tabWidth, std::max(108, size.width())));
            return size;
        }
    private:
        int tabWidth = 184;
    };
    TitleTabs* tabs;
    QPushButton* addTab;
    QPushButton* allTabs;
    QWidget* navigation;
    QPointer<QFrame> switcher;
    QPushButton* newDirectory = nullptr;
    QHBoxLayout* pathRow;
    std::function<void(bool)> switchLayout;
    std::function<void(bool, bool)> placeCommands;
    int commandMode = -1;
    QVector<Tab> locations{Tab{}};
    int active = 0;
    QPushButton *back, *forward, *up, *split, *info;
    QWidget *second, *quick;
    QPushButton* sidebarButton = nullptr;
    QPushButton* editFolder = nullptr;
    QAction* searchIcon = nullptr;
    QTreeWidget* files;
    QPushButton* path;
    QPushButton* parentFolder;
    QLineEdit* secondSearch;
    Id right = 0;
    bool enabled = false;
    struct File { Id id; QString name; qint64 size; };
    QHash<Id, QVector<File>> splitRows;
    int lastWidth = -1;
    bool splitOpen = false;
    bool previewOpen = false;
    QIcon folderIcon;

    QString name(Id id) const {
        for (const auto& f : w.folders_)
            if (f.id == id) return QString::fromStdString(f.name);
        return QStringLiteral("Library");
    }
    Id parentOf(Id id) const {
        for (const auto& f : w.folders_)
            if (f.id == id) return f.parent_id;
        return 0;
    }
    bool exists(Id id) const {
        return !id || std::any_of(w.folders_.begin(), w.folders_.end(),
            [id](const auto& f) { return f.id == id; });
    }
    Place currentPlace() const {
        return {w.currentFolderId_, w.vaultNavigationId(), w.activeNetworkPath_, w.activeNetworkName_};
    }
    QString placeName(const Place& place) const {
        if (place.network.isEmpty()) return name(place.folder);
        return place.path.isEmpty() ? place.title : place.path.section('/', -1);
    }
    void restorePlace(const Place& place) {
        w.currentFolderId_ = exists(place.folder) ? place.folder : 0;
        w.leaveNetworkMode();
        if (!place.network.isEmpty()) {
            w.openNetworkById(place.network, place.path, false);
        }
        if (!w.networkMode_) w.refreshGallery();
    }
    void saveTab() {
        auto& t = locations[active];
        static_cast<Place&>(t) = currentPlace();
        t.query = w.searchEdit_->text();
        t.tags = w.tagFilterNames_;
        t.view = w.viewModeCombo_->currentIndex();
    }
    void activate(int index) {
        if (index < 0 || index >= locations.size() || w.pluginFolder_) return;
        active = index;
        auto& t = locations[index];
        w.leaveNetworkMode();
        w.searchEdit_->setText(t.query);
        w.tagFilterButton_->setSelectedTags(t.tags);
        w.searchTimer_->stop();
        w.viewModeCombo_->setCurrentIndex(t.view);
        restorePlace(t);
    }
    void newTab() {
        if (w.pluginFolder_) return;
        saveTab();
        Tab next;
        next.view = locations[active].view;
        locations.append(next);
        tabs->addTab(folderIcon, QStringLiteral("Library"));
        tabs->setCurrentIndex(tabs->count() - 1);
    }
    void closeTab(int i) {
        if (i < 0 || i >= locations.size() || locations.size() == 1 || w.pluginFolder_) return;
        saveTab();
        const QSignalBlocker block(tabs);
        locations.removeAt(i);
        // Closing a background tab preserves the current folder and query.
        if (i < active) --active;
        else if (i == active) active = std::min(active, locations.size() - 1);
        tabs->removeTab(i);
        tabs->setCurrentIndex(active);
        activate(active);
    }
    void step(bool previous) {
        if (w.pluginFolder_) return;
        Tab& t = locations[active];
        auto& source = previous ? t.back : t.forward;
        auto& target = previous ? t.forward : t.back;
        while (!source.isEmpty()) {
            const Place next = source.takeLast();
            if ((next.network.isEmpty() && !exists(next.folder)) || next == currentPlace()) continue;
            target.append(currentPlace());
            restorePlace(next);
            return;
        }
        sync();
    }
    static QPushButton* action(QWidget* host, const QString& icon, const QString& text) {
        auto* b = new QPushButton(host);
        b->setToolTip(text);
        b->setAccessibleName(text);
        b->setCursor(Qt::PointingHandCursor);
        b->setFixedSize(30, 30);
        b->setIconSize(QSize(16, 16));
        if (!icon.isEmpty()) icons::apply(b, QStringLiteral("arke/") + icon, icons::Tone::Quiet);
        b->setStyleSheet(QStringLiteral(
            "QPushButton { background: transparent; padding: 0; min-height: 28px; border: 0; border-radius: 6px; }"
            "QPushButton:hover { background: rgba(140,140,150,38); }"
            "QPushButton:checked { background: rgba(38, 114, 200, 80); }"
            "QPushButton:focus { border: 1px solid palette(highlight); }"));
        return b;
    }
    // Arke reserves space for the drag region before folding the strip.
    void resizeTitleSearch() {
        if (!enabled || !w.explorerCaption_) return;
        const int width = page->width();
        // Preserve the label and close button for the first two tabs before
        // allocating spare width to search. Each additional tab can fold down.
        const int preferred = std::min(tabs->count(), 3) * 126;
        const int search = std::clamp(std::min(width / 3, width - 410 - preferred), 158, 440);
        if (w.searchEdit_->minimumWidth() != search) w.searchEdit_->setFixedWidth(search);
        const int room = std::max(112, width - search - 208 - 102 - 52);
        const bool overflow = tabs->count() * 102 > room - 34;
        allTabs->setVisible(overflow);
        const int limit = room - (overflow ? 64 : 32);
        tabs->fit(limit);
        if (tabs->maximumWidth() != limit) tabs->setMaximumWidth(limit);
    }

    void makeCaption(QHBoxLayout* top, QPushButton* refresh) {
        auto* host = new QWidget(w.libraryTop_);
        w.explorerCaption_ = host;
        host->setObjectName(QStringLiteral("explorerCaption"));
        host->setFixedHeight(44);
        host->setAcceptDrops(true);
        auto* row = new QHBoxLayout(host);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(0);
        auto* leading = new QWidget(host);
        leading->setFixedWidth(208);
        auto* tools = new QHBoxLayout(leading);
        tools->setContentsMargins(12, 0, 6, 0);
        tools->setSpacing(2);
        auto* mark = new QLabel(leading);
        mark->setPixmap(QIcon(QStringLiteral(":/icons/app.png")).pixmap(18,18));
        mark->setAttribute(Qt::WA_TransparentForMouseEvents);
        tools->addWidget(mark);
        tools->addSpacing(3);
        for (auto* b : {back, forward, refresh}) tools->addWidget(b);
        editFolder = action(leading, "rename", "Rename current folder");
        tools->addWidget(editFolder);
        tools->addStretch();
        sidebarButton = action(leading, "sidebar", "Toggle sidebar");
        sidebarButton->setObjectName(QStringLiteral("titleSidebar"));
        tools->addWidget(sidebarButton);
        connect(sidebarButton, &QPushButton::clicked, this, [this] {
            w.setFolderPaneCollapsed(!w.folderPaneCollapsed_);
        });
        connect(editFolder, &QPushButton::clicked, this, [this] {
            if (w.currentFolderId_) w.beginRenameFolder(w.currentFolderId_);
        });
        row->addWidget(leading);
        row->addWidget(navigation);
        row->addStretch();
        row->addSpacing(12);
        w.addCaptionButtons(host, row);
        top->addWidget(host, 1);
        searchIcon = w.searchEdit_->addAction(icons::lucide(QStringLiteral("arke/search"), icons::Tone::Quiet),
            QLineEdit::LeadingPosition);
        searchIcon->setText(QStringLiteral("Search (Ctrl+F)"));
        auto* commands = w.searchEdit_->addAction(icons::lucide(QStringLiteral("arke/bolt"), icons::Tone::Quiet),
            QLineEdit::TrailingPosition);
        commands->setObjectName(QStringLiteral("libraryCommands"));
        commands->setText(tr("Run a command (Ctrl+Shift+P)"));
        commands->setToolTip(commands->text());
        connect(commands, &QAction::triggered, this, [this] { showSwitcher(true); });
        w.searchEdit_->setToolTip(tr("Search names or tags (Ctrl+F)\nGo to a folder or tab (Ctrl+L)\nRun a command (Ctrl+Shift+P)"));
        connect(searchIcon, &QAction::triggered, w.searchEdit_, [this] { w.searchEdit_->setFocus(); });

    }

    void makeSplit() {
        second = new QWidget(page);
        second->setObjectName(QStringLiteral("splitPane"));
        second->setAttribute(Qt::WA_StyledBackground);
        second->setStyleSheet(QStringLiteral(
            "QWidget#splitPane { background: palette(base); border-left: 1px solid palette(midlight); }"
            "QLineEdit { background: rgba(140,140,150,22); padding: 4px 8px; border-radius: 6px; min-height: 22px; }"));
        auto* layout = new QVBoxLayout(second);
        layout->setContentsMargins(8, 6, 6, 6);
        layout->setSpacing(6);
        auto* row = new QHBoxLayout;
        parentFolder = action(second, QStringLiteral("arrow-up"), QStringLiteral("Up one folder"));
        path = new QPushButton(second);
        path->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        path->setIcon(folderIcon);
        path->setStyleSheet(QStringLiteral("QPushButton { text-align:left; background: rgba(140,140,150,25);"
            " border:0; border-radius:6px; padding:4px 8px; min-height:22px; }"
            "QPushButton:hover { background: rgba(140,140,150,45); }"));
        path->setToolTip(QStringLiteral("Swap folders with the main pane"));
        auto* close = action(second, QStringLiteral("close"), QStringLiteral("Close split view"));
        row->addWidget(parentFolder);
        row->addWidget(path, 1);
        row->addWidget(close);
        layout->addLayout(row);
        secondSearch = new QLineEdit(second);
        secondSearch->setClearButtonEnabled(true);
        secondSearch->setPlaceholderText(QStringLiteral("Search this pane"));
        layout->addWidget(secondSearch);
        files = new QTreeWidget(second);
        files->setObjectName(QStringLiteral("splitFiles"));
        files->setHeaderLabels({QStringLiteral("Name"), QStringLiteral("Size")});
        files->setRootIsDecorated(false);
        files->setUniformRowHeights(true);
        files->header()->setStretchLastSection(false);
        files->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        files->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        layout->addWidget(files, 1);
        connect(close, &QPushButton::clicked, split, &QPushButton::click);
        connect(path, &QPushButton::clicked, this, [this] {
            auto next = right;
            right = w.currentFolderId_;
            secondSearch->clear();
            w.openFolder(next);
        });
        connect(parentFolder, &QPushButton::clicked, this, [this] {
            right = parentOf(right);
            secondSearch->clear();
            renderSecond();
        });
        connect(files, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item, int) {
            const auto id = item->data(0, Qt::UserRole).toLongLong();
            if (id < 0) {
                right = -id;
                secondSearch->clear();
                renderSecond();
            } else w.beginPlayback(id, item->text(0));
        });
        connect(secondSearch, &QLineEdit::textChanged, this, [this] { filterSecond(); });
        second->hide();
    }
    void filterSecond() {
        const auto text = secondSearch->text().trimmed();
        for (int i = 0; i < files->topLevelItemCount(); ++i) {
            auto* item = files->topLevelItem(i);
            item->setHidden(!item->text(0).contains(text, Qt::CaseInsensitive));
        }
    }

    void makeQuickLinks(QHBoxLayout* top, QPushButton* lock) {
        quick = new QWidget(w.folderPane_);
        quick->setObjectName(QStringLiteral("vaultShortcuts"));
        auto* panel = static_cast<QVBoxLayout*>(w.folderPane_->layout());
        panel->insertWidget(0, quick, 0, Qt::AlignTop);
        quick->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);
        auto* grid = new QGridLayout(quick);
        grid->setContentsMargins(0, 0, 0, 4);
        grid->setSpacing(2);
        grid->setAlignment(Qt::AlignTop);
        auto* home = action(quick, "kf-home", "Home");
        home->setObjectName(QStringLiteral("libraryHome"));
        connect(home, &QPushButton::clicked, this, [this] {
            w.searchEdit_->clear();
            w.tagFilterButton_->setSelectedTags({});
            w.searchTimer_->stop();
            w.openFolder(0);
        });
        auto* addFiles = new QToolButton(quick);
        addFiles->setObjectName(QStringLiteral("libraryImport"));
        auto* note = new QToolButton(quick);
        auto* record = new QToolButton(quick);
        auto place = [](QToolButton* b, const QString& text, const QString& icon, const QString& hint) {
            b->setIcon(QIcon(QStringLiteral(":/arke/place-") + icon + QStringLiteral(".png")));
            b->setText(text);
            b->setAccessibleName(text);
            b->setToolTip(hint);
            b->setCursor(Qt::PointingHandCursor);
            b->setFocusPolicy(Qt::StrongFocus);
            b->setStyleSheet(QStringLiteral(
                "QToolButton { font: 12px 'Segoe UI'; color:palette(text); background:transparent;"
                " padding:1px; border: 1px solid transparent; border-radius:6px; }"
                "QToolButton:hover { background:rgba(135,135,145,32); }"
                "QToolButton:focus { border-color:palette(highlight); }"
                "QToolButton[sharing=\"true\"] { background:rgba(41,174,113,38); border-color:rgba(41,174,113,130); }"));
        };
        place(addFiles, "Import", "download", "Import files, a folder, or a package");
        place(note, "Note", "documents", "Create a note");
        place(record, "Record", "user", "Create a record");
        place(w.shareButton_, "Connect", "phone", w.shareButton_->toolTip());
        place(w.pluginMusicButton_, "Music", "music", w.pluginMusicButton_->toolTip());
        connect(addFiles, &QToolButton::clicked, this, [this, addFiles] {
            if (w.networkMode_) {
                w.networkMenu(addFiles);
                return;
            }
            if (!w.importButton_->isEnabled()) return;
            QMenu menu(addFiles);
            menu.setObjectName(QStringLiteral("importMenu"));
            QAction* files = menu.addAction(icons::lucide(QStringLiteral("arke/open")),
                tr("Import file(s)"));
            QAction* folder = menu.addAction(icons::lucide(QStringLiteral("arke/folder")),
                tr("Import folder"));
            QAction* package = menu.addAction(icons::lucide(QStringLiteral("arke/update")),
                tr("Import package"));
            QAction* chosen = menu.exec(addFiles->mapToGlobal(QPoint(0, addFiles->height())));
            if (chosen == files) w.beginImport();
            else if (chosen == folder) w.beginImportFolder();
            else if (chosen == package) w.beginImportPackage();
        });
        connect(note, &QToolButton::clicked, &w, &MainWindow::beginNewNote);
        connect(record, &QToolButton::clicked, &w, &MainWindow::beginNewRecord);
        for (auto* b : {lock, w.settingsButton_}) {
            b->setIconSize(QSize(17,17));
            b->setStyleSheet(home->styleSheet());
            b->setFixedSize(30,30);
            b->setAccessibleName(b->toolTip());
            b->setFocusPolicy(Qt::StrongFocus);
        }
        for (auto* b : {w.updateButton_, w.extensionToolsButton_}) {
            b->setAccessibleName(b->toolTip());
            b->setFocusPolicy(Qt::StrongFocus);
        }
        // Move the same controls between layouts, preserving their connections,
        // sharing indicator, disabled states and conditional visibility.
        const QList<QToolButton*> tiles{addFiles, note, record, w.pluginMusicButton_, w.shareButton_};
        placeCommands = [=](bool sidebar, bool narrow) {
            const int mode = !sidebar ? 0 : narrow ? 1 : 2;
            if (commandMode == mode) return;
            commandMode = mode;
            const bool update = !w.updateButton_->isHidden();
            const bool tools = !w.extensionToolsButton_->isHidden();
            while (auto* cell = grid->takeAt(0)) delete cell;
            quick->setVisible(sidebar);
            home->setText(narrow ? QString() : tr("Home"));
            home->setFixedWidth(narrow ? 32 : 126);
            home->setStyleSheet(QStringLiteral(
                "QPushButton[remote=true] { font-weight:400; }"
                "QPushButton { background: transparent; padding: 0 6px; border: 0; border-radius:6px;"
                " min-height:28px; text-align:left; color:palette(text); font:600 13px 'Segoe UI'; }"
                "QPushButton:hover { background:rgba(140,140,150,32); }"
                "QPushButton:focus { border:1px solid palette(highlight); }"));
            const bool tile = sidebar && !narrow;
            if (sidebar) {
                grid->addWidget(home, 0, 0, 1, narrow ? 1 : 4, Qt::AlignLeft);
                grid->addWidget(w.settingsButton_, narrow ? 1 : 0, narrow ? 0 : 4, Qt::AlignCenter);
                grid->addWidget(lock, narrow ? 2 : 0, narrow ? 0 : 5, Qt::AlignCenter);
                // Update and Tools live in the same tile grid as the other
                // destinations: same cells, same centres, same 65x49 surface.
                const auto placeUtility = [&](QToolButton* b, const QString& label,
                                              const int slot) {
                    b->setText(tile ? label : QString());
                    b->setToolButtonStyle(tile ? Qt::ToolButtonTextUnderIcon : Qt::ToolButtonIconOnly);
                    b->setIconSize(tile ? QSize(22, 22) : QSize(18, 18));
                    b->setFixedSize(tile ? QSize(65, 49) : QSize(32, 32));
                    b->setStyleSheet(tile
                        ? QStringLiteral(
                            "QToolButton { font: 12px 'Segoe UI'; color:palette(text); background:transparent;"
                            " padding:1px; border: 1px solid transparent; border-radius:6px; }"
                            "QToolButton:hover { background:rgba(135,135,145,32); }"
                            "QToolButton:focus { border-color:palette(highlight); }")
                        : QStringLiteral(
                            "QToolButton { background:transparent; border:none; border-radius:16px; padding:0; }"
                            "QToolButton:hover { background:rgba(135,135,145,32); }"
                            "QToolButton:focus { border:1px solid palette(highlight); }"));
                    b->setAccessibleName(tile ? label : b->toolTip());
                    if (tile) grid->addWidget(b, 1 + slot / 3, 2 * (slot % 3), 1, 2, Qt::AlignCenter);
                    else grid->addWidget(b, narrow ? (slot == 6 ? 5 : 6) : 0, 0, Qt::AlignCenter);
                };
                placeUtility(w.updateButton_, QStringLiteral("Update"), 6);
                placeUtility(w.extensionToolsButton_, QStringLiteral("Tools"), 7);
            } else {
                top->addWidget(w.updateButton_);
                top->addWidget(w.extensionToolsButton_);
                for (auto* b : {w.updateButton_, w.extensionToolsButton_}) {
                    b->setText({});
                    b->setToolButtonStyle(Qt::ToolButtonIconOnly);
                    b->setIconSize(QSize(17, 17));
                    b->setFixedSize(30, 30);
                    b->setStyleSheet(QStringLiteral(
                        "QToolButton { background: transparent; border: none; border-radius: 15px; padding: 0; }"
                        "QToolButton:hover { background: rgba(255, 255, 255, 28); }"));
                    b->setAccessibleName(b->toolTip());
                }
            }
            for (int i = 0; i < tiles.size(); ++i) {
                auto* b = tiles[i];
                b->setToolButtonStyle(tile ? Qt::ToolButtonTextUnderIcon : Qt::ToolButtonIconOnly);
                b->setIconSize(tile ? QSize(22,22) : QSize(18,18));
                b->setFixedSize(tile ? QSize(65,49) : QSize(32,32));
                if (tile) grid->addWidget(b, 1 + i / 3, 2 * (i % 3), 1, 2, Qt::AlignCenter);
                else if (i >= 3) {
                    if (sidebar) grid->addWidget(b, i, 0, Qt::AlignCenter);
                    else top->addWidget(b);
                }
                b->setVisible(tile || i >= 3);
            }
            if (!sidebar) {
                top->addWidget(w.settingsButton_);
                top->addWidget(lock);
            }
            w.settingsButton_->show();
            lock->show();
            w.updateButton_->setVisible(update);
            w.extensionToolsButton_->setVisible(tools);
        };
    }

    // The switcher uses the current session's virtual folders only. Never
    // write vault names, paths, or search terms to the system's history.
    void showSwitcher(bool commands) {
        if (!enabled || !page->isVisible() || w.pluginFolder_ || !w.vault_
            || !w.vault_->is_unlocked() || (switcher && switcher->isVisible())) return;
        auto* panel = new QFrame(page, Qt::Popup | Qt::FramelessWindowHint);
        switcher = panel;
        panel->setAttribute(Qt::WA_DeleteOnClose);
        panel->setObjectName(QStringLiteral("vaultSwitcher"));
        panel->setAccessibleName(tr("Go to a folder or run a command"));
        panel->setStyleSheet(QStringLiteral(
            "QFrame#vaultSwitcher { background:palette(button); border:1px solid rgba(135,135,145,80); }"
            "QLineEdit { background:rgba(135,135,145,24); color:palette(text); padding:0 10px;"
            " min-height:36px; border:1px solid palette(highlight); border-radius:6px; }"
            "QListWidget { background:transparent; color:palette(text); border:0; outline:0; }"
            "QListWidget::item { padding:0 8px; height:33px; border-radius:5px; }"
            "QListWidget::item:hover { background:rgba(130,130,140,26); }"
            "QListWidget::item:selected { background:rgba(38,114,200,82); color:palette(text); }"));
        auto* column = new QVBoxLayout(panel);
        column->setContentsMargins(9,9,9,9);
        column->setSpacing(6);
        auto* query = new QLineEdit(panel);
        query->setAccessibleName(tr("Find a folder, tab or command"));
        query->setPlaceholderText(tr("Find a tab or folder, or type > for commands"));
        query->setClearButtonEnabled(true);
        query->addAction(icons::lucide(QStringLiteral("arke/search")), QLineEdit::LeadingPosition);
        column->addWidget(query);
        auto* results = new QListWidget(panel);
        results->setObjectName("switcherResults");
        results->setIconSize(QSize(16,16));
        results->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        results->setTextElideMode(Qt::ElideMiddle);
        results->setUniformItemSizes(true);
        column->addWidget(results, 1);
        auto* empty = new QLabel(tr("No matches"), panel);
        empty->setAlignment(Qt::AlignCenter);
        column->addWidget(empty, 1);
        auto* hint = new QLabel(panel);
        hint->setStyleSheet("color:palette(text); background:transparent; padding:3px 6px; font-size:12px;");
        hint->setWordWrap(true);
        column->addWidget(hint);
        enum Choice { TabChoice, FolderChoice, CommandChoice };
        const QList<QPair<QString,QAbstractButton*>> actions{
            {tr("New tab"), addTab}, {tr("Import files or folders"), w.importButton_},
            {tr("New folder"), newDirectory}, {tr("Toggle sidebar"), sidebarButton},
            {tr("Preview pane"), info}, {tr("Split view"), split},
            {tr("Details"), w.viewModeGroup_->button(0)}, {tr("Icons"), w.viewModeGroup_->button(1)},
            {tr("List"), w.viewModeGroup_->button(2)}, {tr("Music"), w.pluginMusicButton_},
            {tr("Connect a phone"), w.shareButton_}, {tr("Settings"), w.settingsButton_},
            {tr("Lock this PC"), page->findChild<QPushButton*>(QStringLiteral("libraryLock"))}
        };
        auto add = [results](const QString& label, const QIcon& icon, Choice kind, qlonglong id) {
            auto* row = new QListWidgetItem(icon, label, results);
            row->setData(Qt::UserRole, int(kind));
            row->setData(Qt::UserRole + 1, id);
            row->setToolTip(label);
        };
        for (int i = 0; i < tabs->count(); ++i)
            add(tr("Tab   /   %1").arg(tabs->tabToolTip(i)), folderIcon, TabChoice, i);
        add(tr("Library"), folderIcon, FolderChoice, 0);
        QHash<Id,QString> names;
        QHash<Id,Id> parents;
        for (const auto& f : w.folders_) {
            names.insert(f.id, QString::fromStdString(f.name));
            parents.insert(f.id, f.parent_id);
        }
        for (const auto& f : w.folders_) {
            QStringList parts;
            for (Id id = f.id; id && parts.size() < 64; id = parents.value(id)) parts.prepend(names.value(id));
            add(parts.join(QStringLiteral("  /  ")), folderIcon, FolderChoice, f.id);
        }
        for (int i = 0; i < actions.size(); ++i) {
            auto* button = actions[i].second;
            if (button && button->isVisible() && button->isEnabled())
                add(actions[i].first, button->icon(), CommandChoice, i);
        }
        auto filter = [results, hint, empty](const QString& input) {
            const bool command = input.startsWith('>');
            const auto term = input.mid(command ? 1 : 0).trimmed();
            hint->setText(command ? tr("Enter to run   ·   Esc to close")
                                  : tr("Enter to open   ·   Shift+Enter for split view   ·   Esc to close"));
            int first = -1;
            for (int i = 0; i < results->count(); ++i) {
                auto* item = results->item(i);
                const bool show = command == (item->data(Qt::UserRole).toInt() == CommandChoice)
                    && item->text().contains(term, Qt::CaseInsensitive);
                item->setHidden(!show);
                if (show && first == -1) first = i;
            }
            results->setVisible(first >= 0);
            empty->setVisible(first < 0);
            results->setCurrentRow(first);
            if (first >= 0) results->scrollToItem(results->item(first), QAbstractItemView::PositionAtTop);
        };
        connect(query, &QLineEdit::textChanged, panel, filter);
        auto choose = [this, panel, actions, results](bool beside) {
            auto* row = results->currentItem();
            if (!row || row->isHidden()) return;
            const auto kind = row->data(Qt::UserRole).toInt();
            const auto id = row->data(Qt::UserRole + 1).toLongLong();
            if (!panel->isVisible()) return;
            panel->close();
            if (!page->isVisible() || !w.vault_ || !w.vault_->is_unlocked() || w.pluginFolder_) return;
            if (kind == CommandChoice) {
                actions.at(int(id)).second->click();
            } else if (beside) {
                if (!splitOpen) split->click();
                right = kind == TabChoice ? locations.at(int(id)).folder : id;
                secondSearch->clear();
                renderSecond();
            } else if (kind == TabChoice) {
                tabs->setCurrentIndex(int(id));
            } else {
                w.searchEdit_->clear();
                w.tagFilterButton_->setSelectedTags({});
                w.searchTimer_->stop();
                w.openFolder(id);
            }
        };
        connect(results, &QListWidget::itemClicked, panel, [choose](QListWidgetItem*) {
            choose(QApplication::keyboardModifiers().testFlag(Qt::ShiftModifier));
        });
        connect(results, &QListWidget::itemActivated, panel, [choose](QListWidgetItem*) { choose(false); });
        connect(query, &QLineEdit::returnPressed, panel, [choose] {
            choose(QApplication::keyboardModifiers().testFlag(Qt::ShiftModifier));
        });
        for (int delta : {-1,1}) {
            auto* move = new QShortcut(QKeySequence(delta == 1 ? Qt::Key_Down : Qt::Key_Up), query);
            move->setContext(Qt::WidgetShortcut);
            connect(move, &QShortcut::activated, panel, [results,delta] {
                for (int i = results->currentRow() + delta; i >= 0 && i < results->count(); i += delta) {
                    if (!results->item(i)->isHidden()) { results->setCurrentRow(i); break; }
                }
            });
        }
        auto* escape = new QShortcut(QKeySequence(Qt::Key_Escape), panel);
        connect(escape, &QShortcut::activated, panel, &QWidget::close);
        query->setText(commands ? QStringLiteral(">") : QString());
        filter(query->text());
        const int width = std::min(550, page->width() - 24);
        panel->setFixedWidth(width);
        auto fitRows = [panel, width, results, query, hint, page = this->page] {
            int rows = 0;
            for (int i = 0; i < results->count() && rows < 8; ++i) {
                if (!results->item(i)->isHidden()) ++rows;
            }
            const int itemHeight = std::max(33, results->sizeHintForRow(0));
            const int controls = query->sizeHint().height() + hint->sizeHint().height() + 38;
            panel->resize(width, std::min(page->height() - 94, controls + std::max(1,rows)*itemHeight));
        };
        connect(query, &QLineEdit::textChanged, panel, [fitRows] { fitRows(); });
        fitRows();
        panel->move(page->mapToGlobal(QPoint((page->width()-width)/2, 54)));
        panel->show();
        query->setFocus();
    }

    void makeTabs() {
        navigation = new QWidget(w.libraryTop_);
        navigation->setAcceptDrops(true);
        auto* row = new QHBoxLayout(navigation);
        row->setContentsMargins(0,0,0,0);
        row->setSpacing(2);
        tabs = new TitleTabs(navigation);
        tabs->setAcceptDrops(true);
        tabs->setObjectName(QStringLiteral("libraryTabs"));
        tabs->setAccessibleName(tr("Open tabs"));
        tabs->setDocumentMode(true);
        tabs->setDrawBase(false);
        tabs->setExpanding(false);
        tabs->setMovable(true);
        tabs->setUsesScrollButtons(false);
        tabs->setElideMode(Qt::ElideMiddle);
        tabs->setIconSize(QSize(14,14));
        tabs->setMinimumWidth(56);
        tabs->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        tabs->setStyleSheet(QStringLiteral(
            "QTabBar::tab { background:transparent; color:palette(text); height:30px;"
            " padding:0 5px; margin:0 1px; min-width:0px;"
            " border:1px solid transparent; border-radius:6px; font:13px 'Segoe UI'; }"
            "QTabBar::tab:hover { background:rgba(140,140,150,22); }"
            "QTabBar::tab:selected { background:rgba(140,140,150,36); border-color:rgba(140,140,150,60); }"));
        tabs->addTab(folderIcon, tr("Library"));
        row->addWidget(tabs);
        allTabs = action(navigation, "view-list", "All tabs");
        allTabs->hide();
        row->addWidget(allTabs);
        addTab = action(navigation, "plus", "New tab (Ctrl+T)");
        addTab->setObjectName(QStringLiteral("newLibraryTab"));
        row->addWidget(addTab);
        connect(addTab, &QPushButton::clicked, this, &LibraryExplorer::newTab);
        allTabs->setToolTip(tr("Find a tab or folder (Ctrl+L)"));
        allTabs->setAccessibleName(allTabs->toolTip());
        connect(allTabs, &QPushButton::clicked, this, [this] { showSwitcher(false); });
        connect(tabs, &QTabBar::tabMoved, this, [this](int from, int to) {
            locations.move(from, to);
            active = tabs->currentIndex();
        });
        connect(tabs, &QTabBar::currentChanged, this, [this](int index) {
            if (index == active || index < 0) return;
            saveTab();
            activate(index);
        });
    }

    void updateTabButtons() {
        for (int i = 0; i < tabs->count(); ++i) {
            if (locations.size() == 1) {
                tabs->setTabButton(i, QTabBar::RightSide, nullptr);
                continue;
            }
            if (tabs->tabButton(i, QTabBar::RightSide)) continue;
            auto* close = action(tabs, "close", "Close tab");
            close->setStyleSheet(QStringLiteral(
                "QPushButton { background:transparent; border:none; padding:0; min-height:16px; border-radius:4px; }"
                "QPushButton:hover { background:rgba(140,140,150,65); }"));
            close->setFixedSize(16,16);
            close->setIconSize(QSize(12,12));
            tabs->setTabButton(i, QTabBar::RightSide, close);
            connect(close, &QPushButton::clicked, this, [this, close] {
                for (int index = 0; index < tabs->count(); ++index) {
                    if (tabs->tabButton(index, QTabBar::RightSide) == close) {
                        closeTab(index);
                        break;
                    }
                }
            });
        }
        resizeTitleSearch();
    }

    template<class Fn>
    void key(const QString& sequence, Fn fn) {
        auto* shortcut = new QShortcut(QKeySequence(sequence), page);
        shortcut->setContext(Qt::WidgetWithChildrenShortcut);
        connect(shortcut, &QShortcut::activated, this, [this, fn] {
            if (enabled && !w.pluginFolder_ && page->isVisible()) fn();
        });
    }

public:
    void goBack() { step(true); }
    void showPreview() {
        if (!info->isChecked()) info->click();
    }

    void setRemoteMode(bool remote) {
        if (auto* add = w.folderPane_->findChild<QToolButton*>(QStringLiteral("libraryImport"))) {
            add->setToolTip(remote ? tr("Upload, download or import")
                                   : tr("Import files, a folder, or a package"));
        }
        w.tagFilterButton_->setEnabled(!remote);
        if (auto* home = w.folderPane_->findChild<QPushButton*>(QStringLiteral("libraryHome"))) {
            home->setProperty("remote", remote);
            home->style()->unpolish(home);
            home->style()->polish(home);
            if (remote) home->clearFocus();
        }
    }

    LibraryExplorer(MainWindow& owner, QWidget* parent, QWidget* side, const QIcon& folder,
                    QLabel* title, QWidget* modes, QLabel* mark, QPushButton* lock)
        : QObject(parent), w(owner), page(parent), preview(side), folderIcon(folder) {
        auto* bar = w.libraryTop_;
        auto* layout = static_cast<QVBoxLayout*>(bar->layout());
        auto* top = static_cast<QHBoxLayout*>(layout->itemAt(0)->layout());
        auto* filter = static_cast<QHBoxLayout*>(layout->itemAt(1)->layout());
        pathRow = filter;
        back = action(bar, "arrow-left", "Back (Alt+Left)");
        forward = action(bar, "arrow-right", "Forward (Alt+Right)");
        auto* refresh = action(bar, "refresh", "Refresh (F5)");
        back->setObjectName(QStringLiteral("libraryBack"));
        forward->setObjectName(QStringLiteral("libraryForward"));
        makeTabs();
        if (w.captionBar_) makeCaption(top, refresh);
        else for (auto* b : {back, forward, refresh}) top->insertWidget(top->count()-2, b);
        if (!w.captionBar_) top->insertWidget(2, navigation);
        up = action(bar, "arrow-up", "Up one folder (Alt+Up)");
        filter->insertWidget(0, up);
        auto* newFolder = action(bar, "folder-plus", "New folder");
        newDirectory = newFolder;
        filter->insertWidget(2, newFolder);
        info = action(bar, "preview", "Preview pane (Alt+P)");
        split = action(bar, "split", "Split view (F6)");
        split->setObjectName(QStringLiteral("splitView"));
        info->setObjectName(QStringLiteral("previewPane"));
        for (auto* b : {info, split}) {
            b->setCheckable(true);
            filter->addWidget(b);
        }
        makeQuickLinks(top, lock);
        makeSplit();
        connect(back, &QPushButton::clicked, this, [this] { step(true); });
        connect(forward, &QPushButton::clicked, this, [this] { step(false); });
        connect(refresh, &QPushButton::clicked, &w, &MainWindow::refreshGallery);
        connect(up, &QPushButton::clicked, &w, &MainWindow::goUpFolder);
        connect(newFolder, &QPushButton::clicked, this, [this] {
            if (w.networkMode_) w.networkTransfer(8);
            else w.beginNewFolder();
        });
        connect(split, &QPushButton::clicked, this, [this](bool on) {
            splitOpen = on;
            if (on) {
                right = w.currentFolderId_;
                secondSearch->clear();
                info->setChecked(false);
                if (w.pendingSelection_.empty()) w.pendingSelection_ = w.selectedRows();
                w.refreshGallery();
            } else {
                splitRows.clear();
                files->clear();
            }
            info->setChecked(!on && previewOpen);
            w.layoutLibraryChrome();
        });
        previewOpen = QSettings().value(QStringLiteral("gallery/preview"), false).toBool();
        info->setChecked(previewOpen);
        connect(info, &QPushButton::clicked, this, [this](bool on) {
            previewOpen = on;
            QSettings().setValue(QStringLiteral("gallery/preview"), on);
            if (on && splitOpen) split->click();
            w.layoutLibraryChrome();
        });
        key("Ctrl+L", [this] { showSwitcher(false); });
        key("Ctrl+Shift+P", [this] { showSwitcher(true); });
        key("Ctrl+T", [this] { newTab(); });
        key("Ctrl+W", [this] { closeTab(active); });
        key("Ctrl+Tab", [this] { tabs->setCurrentIndex((active + 1) % tabs->count()); });
        key("Ctrl+Shift+Tab", [this] { tabs->setCurrentIndex((active + tabs->count() - 1) % tabs->count()); });
        key("Alt+Left", [this] { step(true); });
        key("Alt+Right", [this] { step(false); });
        key("Alt+Up", [this] { w.goUpFolder(); });
        key("Ctrl+F", [this] { w.searchEdit_->setFocus(); w.searchEdit_->selectAll(); });
        key("F5", [this] { w.refreshGallery(); });
        key("F6", [this] { split->click(); });
        key("Alt+P", [this] { info->click(); });

        const auto oldPane = w.folderPane_->styleSheet();
        const auto oldModeButton = w.viewModeGroup_->button(0)->styleSheet();
        const auto oldImport = w.importButton_->styleSheet();
        const auto oldModes = modes->styleSheet();
        const auto oldSort = w.sortButton_->styleSheet();
        const auto oldSearch = w.searchEdit_->styleSheet();
        connect(qApp, &QApplication::paletteChanged, this, [this] {
            QTimer::singleShot(0, this, [this] { applyColors(); });
        });
        switchLayout = [=](bool on) {
            enabled = on;
            lastWidth = -1;
            w.iconList_->setProperty("explorerLayout", on);
            if (!on && splitOpen) split->click();
            navigation->setVisible(on);
            placeCommands(on, w.folderPaneCollapsed_);
            if (!w.explorerCaption_) {
                for (auto* button : {back, forward, refresh}) button->setVisible(on);
            }
            title->setVisible(!on);
            for (auto* b : {up, newFolder, info, split}) b->setVisible(on);
            top->setSpacing(on ? 3 : 8);
            filter->setSpacing(on ? 4 : 8);
            layout->setContentsMargins(on ? 10 : 16, on ? 6 : 10, 10, on ? 5 : 10);
            layout->setSpacing(on ? 3 : 8);
            if (w.explorerCaption_) {
                auto* caption = static_cast<QHBoxLayout*>(w.explorerCaption_->layout());
                // Classic uses this stretch between the label and commands.
                // Explorer needs the whole row for caption dragging.
                top->setStretch(2, on ? 0 : 1);
                w.explorerCaption_->setVisible(on);
                mark->setVisible(!on);
                searchIcon->setVisible(on);
                if (on) {
                    layout->setContentsMargins(0, 0, 0, 5);
                    layout->setSpacing(0);
                    filter->setContentsMargins(w.folderPaneCollapsed_ ? 54 : 230, 0, 8, 0);
                    filter->removeWidget(w.searchEdit_);
                    caption->insertWidget(4, w.searchEdit_);
                    layout->removeWidget(w.crumbHost_);
                    filter->insertWidget(1, w.crumbHost_, 1);
                    filter->insertWidget(2, w.importButton_);
                } else {
                    filter->setContentsMargins(0, 0, 0, 0);
                    caption->removeWidget(w.searchEdit_);
                    filter->removeWidget(w.crumbHost_);
                    filter->removeWidget(w.importButton_);
                    filter->insertWidget(1, w.searchEdit_, 1);
                    layout->addWidget(w.crumbHost_);
                    top->insertWidget(3, w.importButton_);
                }
                w.searchEdit_->show();
                w.updateCaption();
            } else if (on) {
                filter->removeWidget(w.searchEdit_);
                top->insertWidget(top->indexOf(w.importButton_), w.searchEdit_, 1);
                layout->removeWidget(w.crumbHost_);
                filter->insertWidget(1, w.crumbHost_, 1);
            } else {
                top->removeWidget(w.searchEdit_);
                filter->insertWidget(1, w.searchEdit_, 1);
                filter->removeWidget(w.crumbHost_);
                layout->addWidget(w.crumbHost_);
            }
            w.crumbHost_->setObjectName(QStringLiteral("vaultPath"));
            w.crumbHost_->setAttribute(Qt::WA_StyledBackground, on);
            w.crumbHost_->setMinimumHeight(on ? 32 : 40);
            w.crumbHost_->setStyleSheet(on
                ? QStringLiteral("QWidget#vaultPath { background: rgba(140,140,150,24); border-radius: 7px; }")
                : QStringLiteral("background: transparent;"));
            w.searchEdit_->setStyleSheet(on ? QStringLiteral(
                "QLineEdit { background: rgba(140,140,150,25); border: 1px solid rgba(140,140,150,21);"
                " padding: 4px 10px; min-height: 23px; border-radius: 7px; font: 13px 'Segoe UI'; }"
                "QLineEdit:focus { border-color: palette(highlight); }") : oldSearch);
            w.searchEdit_->setMinimumWidth(on ? 110 : 160);
            w.searchEdit_->setMaximumWidth(on ? 430 : QWIDGETSIZE_MAX);
            resizeTitleSearch();
            // Leave enough text space for "Extra large" beside the drop-down arrow.
            w.tileSizeCombo_->setMaximumWidth(128);
            w.tileSizeCombo_->setStyleSheet(on ? QStringLiteral(
                "QComboBox { padding: 0 24px 0 8px; font: 13px 'Segoe UI'; }"
                "QComboBox::drop-down { width: 22px; }") : QString());
            w.tagFilterButton_->setMinimumWidth(on ? 105 : 150);
            w.tagFilterButton_->setMaximumWidth(on ? 138 : QWIDGETSIZE_MAX);
            modes->setStyleSheet(on ? QStringLiteral("QWidget#viewModes { background: transparent; border: none; }") : oldModes);
            for (auto* mode : w.viewModeGroup_->buttons()) {
                mode->setStyleSheet(on ? info->styleSheet() : oldModeButton);
                mode->setFixedSize(on ? 30 : 32, on ? 30 : 32);
            }
            w.importButton_->setStyleSheet(on ? info->styleSheet() : oldImport);
            w.importButton_->setFixedSize(on ? 30 : 36, on ? 30 : 36);
            w.importButton_->setIconSize(on ? QSize(18,18) : QSize(22,22));
            w.sortButton_->setStyleSheet(on ? info->styleSheet() : oldSort);
            w.sortButton_->setMaximumWidth(on ? 32 : QWIDGETSIZE_MAX);

            w.folderPaneLabel_->setText(QStringLiteral("Folders"));
            w.folderPaneToggle_->setVisible(!on || !w.explorerCaption_);
            w.folderPane_->layout()->setContentsMargins(on ? 8 : 6, 6, on ? 8 : 6, 6);
            w.folderPane_->setStyleSheet(on ? oldPane + QStringLiteral(
                "QWidget#folderPane { background: palette(alternate-base); border-right: 1px solid rgba(140,140,150,32); }"
                "QLabel#folderPaneTitle { color: palette(text); font: 600 13px 'Segoe UI'; }"
                "QTreeWidget#folderTree { background:rgba(140,140,150,12); padding:3px; border-radius:8px;"
                " border:1px solid rgba(140,140,150,26); font:13px 'Segoe UI'; }"
                "QTreeWidget#folderTree::item { min-height: 31px; padding-left: 4px; }"
                "QTreeWidget#folderTree::item:hover { background: rgba(140,140,150,35); }") : oldPane);
            w.detailsTree_->setAlternatingRowColors(!on);
            w.detailsTree_->setIconSize(QSize(on ? 18 : 16, on ? 18 : 16));
            w.detailsTree_->setColumnWidth(0, on ? 224 : 100);
            w.detailsTree_->setColumnWidth(5, on ? 74 : 100);
            w.detailsTree_->setColumnWidth(1, on ? 80 : 100);
            w.detailsTree_->setColumnWidth(6, on ? 160 : 100);
            auto* header = w.detailsTree_->header();
            header->setStretchLastSection(false);
            header->moveSection(header->visualIndex(6), on ? 1 : 6);
            header->moveSection(header->visualIndex(5), on ? 3 : 5);
            header->setStretchLastSection(!on);
            w.applyGalleryColumnPreferences();
            applyColors();
            w.updateSortButton();
            w.rebuildBreadcrumb();
            w.layoutLibraryChrome();
        };
        switchLayout(QSettings().value(QStringLiteral("gallery/explorer"), true).toBool());
    }

    void reloadLayout() {
        const bool selected = QSettings().value(QStringLiteral("gallery/explorer"), true).toBool();
        if (selected != enabled) switchLayout(selected);
    }

    bool isEnabled() const { return enabled; }
    QTabBar* tabBar() const { return tabs; }
    // Drop/middle-click target: open a folder in a fresh tab without touching
    // the current tab's back/forward history.
    void openInNewTab(Id id) {
        if (!exists(id)) return;
        openPlaceInNewTab({id, {}, {}, {}});
    }

    void openPlaceInNewTab(const Place& place) {
        if (w.pluginFolder_) return;
        saveTab();
        Tab next;
        static_cast<Place&>(next) = place;
        next.view = locations[active].view;
        locations.append(next);
        tabs->addTab(folderIcon, placeName(place));
        tabs->setCurrentIndex(tabs->count() - 1);
    }
    void refreshColumns() {
        lastWidth = -1;
        w.layoutLibraryChrome();
    }

    void applyColors() {
        if (searchIcon) {
            searchIcon->setIcon(icons::lucide(QStringLiteral("arke/search"), icons::Tone::Quiet));
            if (auto* command = w.searchEdit_->findChild<QAction*>(QStringLiteral("libraryCommands"))) {
                command->setVisible(enabled);
                command->setIcon(icons::lucide(QStringLiteral("arke/bolt"), icons::Tone::Quiet));
            }
        }
        w.folderPaneToggle_->setIcon(icons::lucide(w.folderPaneCollapsed_ ?
            QStringLiteral("chevron-right") : QStringLiteral("chevron-left")));
        const auto style = QStringLiteral(
            "QTreeWidget { background: palette(button); border:none; color: palette(text);"
            " font: 13px 'Segoe UI'; padding: 3px 6px; }"
            "QTreeWidget::item { padding: 3px 6px; min-height: 27px; }"
            "QTreeWidget::item:hover { background: rgba(140,140,150,30); }"
            "QTreeWidget::item:selected { background: rgba(38, 114, 200, 90); color: palette(text); }"
            "QHeaderView { background: palette(button); border:none; padding:0; }"
            "QHeaderView::section { color: palette(text); background: palette(button);"
            " border: none; font: 12px 'Segoe UI'; padding: 7px; }");
        files->setStyleSheet(style);
        w.detailsTree_->setStyleSheet(enabled ? style : QString());
        w.sortButton_->setIcon(enabled ? icons::lucide(QStringLiteral("arke/sort")) : QIcon());
    }

    void sync() {
        static_cast<Place&>(locations[active]) = currentPlace();
        updateTabButtons();
        for (int i = 0; i < tabs->count(); ++i) {
            const auto label = placeName(locations[i]);
            tabs->setTabText(i, QString(label).replace("&","&&"));
            tabs->setTabToolTip(i, label);
        }
        back->setEnabled(!locations[active].back.isEmpty());
        forward->setEnabled(!locations[active].forward.isEmpty());
        up->setEnabled(w.networkMode_ || w.currentFolderId_ != 0);
        if (editFolder) editFolder->setEnabled(!w.networkMode_ && w.currentFolderId_ != 0 && !w.pluginFolder_);
        w.searchEdit_->setPlaceholderText(enabled
            ? QStringLiteral("Search %1 (Ctrl+F)").arg(placeName(locations[active]))
            : QStringLiteral("Search names or tags"));
    }
    void visit(Id id) {
        if (id == w.currentFolderId_ && !w.networkMode_) return;
        rememberPlace();
    }
    void visitRemote(const QString& network, const QString& path) {
        if (network != w.vaultNavigationId() || path != w.activeNetworkPath_) rememberPlace();
    }
    void rememberPlace() {
        auto& current = locations[active];
        current.back.append(currentPlace());
        if (current.back.size() > 100) current.back.removeFirst();
        current.forward.clear();
    }
    void clear() {
        if (switcher) {
            switcher->close();
            switcher = nullptr;
        }
        const QSignalBlocker block(tabs);
        while (tabs->count() > 1) tabs->removeTab(tabs->count() - 1);
        locations = {Tab{}};
        active = 0;
        right = 0;
        splitRows.clear();
        files->clear();
        secondSearch->clear();
        path->setText({});
        splitOpen = false;
        split->setChecked(false);
        info->setChecked(previewOpen);
        sync();
    }
    void populate(const std::vector<core::VideoInfo>& videos) {
        if (!splitOpen) return;
        splitRows.clear();
        for (const auto& video : videos) {
            splitRows[video.folder_id].append(File{video.id, QString::fromStdString(video.display_name),
                qint64(video.original_size)});
        }
        renderSecond();
    }
    void renderSecond() {
        if (!exists(right)) right = 0;
        path->setText(path->fontMetrics().elidedText(name(right), Qt::ElideMiddle,
            std::max(80, path->width() - 42)).replace("&","&&"));
        parentFolder->setEnabled(right != 0);
        files->setUpdatesEnabled(false);
        files->clear();
        for (const auto& f : w.folders_) {
            if (f.parent_id != right) continue;
            auto* item = new QTreeWidgetItem(files);
            item->setText(0, QString::fromStdString(f.name));
            item->setIcon(0, folderIcon);
            item->setData(0, Qt::UserRole, -qlonglong(f.id));
        }
        const auto fileIcon = QIcon(QStringLiteral(":/arke/place-documents.png"));
        const auto it = splitRows.constFind(right);
        if (it != splitRows.constEnd()) {
            for (const auto& video : it.value()) {
                auto* item = new QTreeWidgetItem(files);
                item->setText(0, video.name);
                item->setText(1, QLocale().formattedDataSize(video.size));
                item->setIcon(0, fileIcon);
                item->setData(0, Qt::UserRole, qlonglong(video.id));
            }
        }
        filterSecond();
        files->setUpdatesEnabled(true);
    }
    int arrange(int x, int top, int bottom) {
        const bool available = enabled && !w.pluginFolder_;
        if (enabled && pathRow) {
            const bool narrow = page->width() - x < 685;
            const int width = narrow ? 36 : 138;
            if (w.tagFilterButton_->maximumWidth() != width) {
                w.tagFilterButton_->setMinimumWidth(narrow ? 36 : 125);
                w.tagFilterButton_->setMaximumWidth(width);
                w.tagFilterButton_->update();
            }
        }
        if (w.explorerCaption_) {
            resizeTitleSearch();
            sidebarButton->setToolTip(w.folderPaneCollapsed_ ? tr("Show sidebar") : tr("Hide sidebar"));
            editFolder->setEnabled(available && !w.networkMode_ && w.currentFolderId_ != 0);
            back->parentWidget()->setEnabled(available);
        }
        if (enabled) {
            placeCommands(true, w.folderPaneCollapsed_);
            if (w.explorerCaption_) {
                const int left = w.folderPaneCollapsed_ ? 54 : 230;
                if (pathRow->contentsMargins().left() != left) pathRow->setContentsMargins(left, 0, 8, 0);
            }
        }
        navigation->setEnabled(available);
        split->setEnabled(available);
        info->setEnabled(available);
        const int room = page->width() - x;
        const int height = std::max(0, page->height() - top - bottom);
        const bool two = available && splitOpen;
        const bool showInfo = available && previewOpen && !two;
        second->setVisible(two);
        preview->setVisible(showInfo);
        const int width = two ? room / 2 : (showInfo ? std::clamp(room / 3, 216, 324) : 0);
        // Keep the entire name and size visible even with both panes at minimum width.
        const int space = room - width;
        if (enabled && space != lastWidth && space > 0) {
            lastWidth = space;
            const int minName = space < 390 ? 120 : 182;
            int rest = space - 38;
            for (int i : {1, 6, 5, 2, 3, 4}) {
                const int needed = i == 6 ? 168 : i == 1 ? 80 : i == 5 ? 66 : 96;
                const bool userHidden = (w.hiddenGalleryColumns_ & (1 << i)) != 0;
                const bool fits = !userHidden && rest >= minName + needed;
                w.detailsTree_->setColumnHidden(i, !fits);
                if (fits) {
                    w.detailsTree_->setColumnWidth(i, needed);
                    rest -= needed;
                }
            }
            w.detailsTree_->setColumnWidth(0, std::max(80, rest));
            w.sortButton_->setVisible(true);
        }
        if (!width) return 0;
        (two ? second : preview)->setGeometry(page->width() - width, top, width, height);
        return width;
    }
};

} // namespace videovault::app
