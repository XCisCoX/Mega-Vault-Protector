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
#include <QTabBar>
#include <QToolButton>
#include <QTreeWidget>
#include <algorithm>

namespace videovault::app {

// The two chrome layouts share the same gallery, commands and vault session.
// Navigation state lives only as long as this unlocked session.
class LibraryExplorer final : public QObject {
    using Id = std::int64_t;
    struct Tab {
        Id folder = 0;
        QVector<Id> back, forward;
        QString query;
        QStringList tags;
        int view = 0;
    };
    MainWindow& w;
    QWidget* page;
    QWidget* preview;
    QTabBar* tabs;
    QVector<Tab> locations{Tab{}};
    int active = 0;
    QPushButton *back, *forward, *up, *split, *info, *toggle;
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
    void saveTab() {
        auto& t = locations[active];
        t.folder = w.currentFolderId_;
        t.query = w.searchEdit_->text();
        t.tags = w.tagFilterNames_;
        t.view = w.viewModeCombo_->currentIndex();
    }
    void activate(int index) {
        if (index < 0 || index >= locations.size() || w.pluginFolder_) return;
        active = index;
        auto& t = locations[index];
        w.currentFolderId_ = exists(t.folder) ? t.folder : 0;
        w.searchEdit_->setText(t.query);
        w.tagFilterButton_->setSelectedTags(t.tags);
        w.searchTimer_->stop();
        w.viewModeCombo_->setCurrentIndex(t.view);
        w.refreshGallery();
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
        tabs->removeTab(i);
        activate(tabs->currentIndex());
    }
    void step(bool previous) {
        if (w.pluginFolder_) return;
        Tab& t = locations[active];
        auto& source = previous ? t.back : t.forward;
        auto& target = previous ? t.forward : t.back;
        while (!source.isEmpty()) {
            const Id next = source.takeLast();
            if (!exists(next) || next == w.currentFolderId_) continue;
            target.append(w.currentFolderId_);
            w.currentFolderId_ = next;
            w.refreshGallery();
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
        if (!icon.isEmpty()) icons::apply(b, icon, icons::Tone::Quiet);
        b->setStyleSheet(QStringLiteral(
            "QPushButton { background: transparent; padding: 0; min-height: 28px; border: 0; border-radius: 6px; }"
            "QPushButton:hover { background: rgba(140,140,150,38); }"
            "QPushButton:checked { background: rgba(38, 114, 200, 80); }"
            "QPushButton:focus { border: 1px solid palette(highlight); }"));
        return b;
    }
    void updateTabButtons() {
        for (int i = 0; i < tabs->count(); ++i) {
            auto* close = tabs->tabButton(i, QTabBar::RightSide);
            if (tabs->count() == 1) {
                if (close) {
                    tabs->setTabButton(i, QTabBar::RightSide, nullptr);
                    close->deleteLater();
                }
                continue;
            }
            if (close) continue;
            auto* x = action(tabs, "x", "Close tab (Ctrl+W)");
            x->setIconSize(QSize(12, 12));
            x->setFixedSize(18, 18);
            x->setStyleSheet(QStringLiteral(
                "QPushButton { background: transparent; padding: 0; min-height: 16px; border: 0; border-radius: 4px; }"
                "QPushButton:hover { background: rgba(140,140,150,60); }"));
            tabs->setTabButton(i, QTabBar::RightSide, x);
            connect(x, &QPushButton::clicked, this, [this, x] {
                for (int n = 0; n < tabs->count(); ++n)
                    if (tabs->tabButton(n, QTabBar::RightSide) == x) { closeTab(n); return; }
            });
        }
    }

    // Keep an equal amount of space on either side of the search field.
    // The vacant portions are real Windows caption hit targets.
    void resizeTitleSearch() {
        if (!enabled || !w.explorerCaption_) return;
        const int width = page->width();
        const int rest = std::clamp(qRound(0.45 * (width - (w.folderPaneCollapsed_ ? 0 : 208))), 280, 600);
        const int text = w.searchEdit_->fontMetrics().horizontalAdvance(w.searchEdit_->text()) + 78;
        const int desired = std::min(std::max(rest, text), std::max(160, width - 440));
        if (w.searchEdit_->minimumWidth() != desired) w.searchEdit_->setFixedWidth(desired);
    }

    void makeCaption(QHBoxLayout* top, QPushButton* refresh) {
        auto* host = new QWidget(w.libraryTop_);
        w.explorerCaption_ = host;
        host->setObjectName(QStringLiteral("explorerCaption"));
        host->setFixedHeight(44);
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
        editFolder = action(leading, "pencil", "Rename current folder");
        tools->addWidget(editFolder);
        tools->addStretch();
        sidebarButton = action(leading, {}, "Toggle sidebar");
        sidebarButton->setObjectName(QStringLiteral("titleSidebar"));
        tools->addWidget(sidebarButton);
        connect(sidebarButton, &QPushButton::clicked, this, [this] {
            w.setFolderPaneCollapsed(!w.folderPaneCollapsed_);
        });
        connect(editFolder, &QPushButton::clicked, this, [this] {
            if (w.currentFolderId_) w.beginRenameFolder(w.currentFolderId_);
        });
        row->addWidget(leading);
        row->addStretch();
        row->addStretch();
        row->addSpacing(208 - 3 * 34);
        w.addCaptionButtons(host, row);
        top->addWidget(host, 1);
        searchIcon = w.searchEdit_->addAction(icons::lucide(QStringLiteral("search"), icons::Tone::Quiet),
            QLineEdit::LeadingPosition);
        searchIcon->setText(QStringLiteral("Search (Ctrl+F)"));
        connect(searchIcon, &QAction::triggered, w.searchEdit_, [this] { w.searchEdit_->setFocus(); });
        connect(w.searchEdit_, &QLineEdit::textChanged, this, [this] { resizeTitleSearch(); });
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
        auto* close = action(second, QStringLiteral("x"), QStringLiteral("Close split view"));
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

    void makeQuickLinks() {
        quick = new QWidget(w.folderPane_);
        auto* grid = new QGridLayout(quick);
        grid->setContentsMargins(0, 0, 0, 6);
        grid->setSpacing(1);
        auto link = [this, grid](int i, const char* text, const char* icon, const char* color, auto fn) {
            auto* b = new QToolButton(quick);
            b->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
            if (i == 5) {
                QPixmap note(40,40);
                note.fill(Qt::transparent);
                QPainter p(&note);
                p.setRenderHint(QPainter::Antialiasing);
                p.setBrush(QColor(QString::fromLatin1(color)));
                p.setPen(Qt::NoPen);
                p.drawEllipse(3,25,12,10);
                p.drawEllipse(23,21,12,10);
                p.drawRect(11,9,4,22);
                p.drawRect(31,5,4,21);
                p.drawPolygon(QPolygon({QPoint(11,9),QPoint(35,4),QPoint(35,11),QPoint(11,16)}));
                p.end();
                b->setIcon(QIcon(note));
            } else b->setIcon(icons::lucideSolid(QString::fromLatin1(icon), QColor(QString::fromLatin1(color))));
            b->setText(QString::fromLatin1(text));
            b->setCursor(Qt::PointingHandCursor);
            b->setIconSize(QSize(19, 19));
            b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            b->setFixedHeight(52);
            b->setStyleSheet(QStringLiteral(
                "QToolButton { font: 12px 'Segoe UI'; color: palette(text); border: none; background: transparent;"
                " padding: 2px; border-radius: 6px; } QToolButton:hover { background: rgba(140,140,150,34); }"
                "QToolButton:focus { border: 1px solid palette(highlight); }"));
            grid->addWidget(b, i / 3, i % 3);
            connect(b, &QToolButton::clicked, this, fn);
        };
        link(0, "Home", "folder-open", "#52bbef", [this] { w.openFolder(0); });
        link(1, "Import", "download", "#54bc83", [this] { if (w.importButton_->isEnabled()) w.beginImport(); });
        link(2, "Folder", "folder-plus", "#e7ae4c", [this] { w.beginNewFolder(); });
        link(3, "Note", "square-pen", "#c48ce7", [this] { w.beginNewNote(); });
        link(4, "Record", "bookmark-plus", "#4fc3bc", [this] { w.beginNewRecord(); });
        link(5, "Music", "headphones", "#ed818a", [this] { w.pluginMusicButton_->click(); });
        static_cast<QVBoxLayout*>(w.folderPane_->layout())->insertWidget(0, quick);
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
    LibraryExplorer(MainWindow& owner, QWidget* parent, QWidget* side, const QIcon& folder,
                    QLabel* title, QWidget* modes, QLabel* mark, QWidget* commands)
        : QObject(parent), w(owner), page(parent), preview(side), folderIcon(folder) {
        auto* bar = w.libraryTop_;
        auto* layout = static_cast<QVBoxLayout*>(bar->layout());
        auto* top = static_cast<QHBoxLayout*>(layout->itemAt(0)->layout());
        auto* filter = static_cast<QHBoxLayout*>(layout->itemAt(1)->layout());
        auto* nav = new QWidget(bar);
        auto* navRow = new QHBoxLayout(nav);
        navRow->setContentsMargins(0,0,0,0);
        navRow->setSpacing(1);
        back = action(nav, "arrow-left", "Back (Alt+Left)");
        forward = action(nav, "arrow-right", "Forward (Alt+Right)");
        auto* refresh = action(nav, "refresh-cw", "Refresh (F5)");
        if (w.captionBar_) makeCaption(top, refresh);
        else for (auto* b : {back, forward, refresh}) navRow->addWidget(b);
        tabs = new QTabBar(nav);
        tabs->setObjectName(QStringLiteral("libraryTabs"));
        tabs->setDocumentMode(true);
        tabs->setDrawBase(false);
        tabs->setElideMode(Qt::ElideRight);
        tabs->setUsesScrollButtons(true);
        tabs->setExpanding(false);
        tabs->setIconSize(QSize(16, 16));
        tabs->setStyleSheet(QStringLiteral(
            "QTabBar::tab { background: transparent; padding: 0 9px; margin: 0 1px; min-width: 52px;"
            " max-width: 145px; height: 30px; border: 1px solid transparent; border-radius: 6px; color: palette(text); }"
            "QTabBar::tab:hover { background: rgba(140,140,150,22); }"
            "QTabBar::tab:selected { background: rgba(140,140,150,34); border: 1px solid rgba(140,140,150,54); }"));
        tabs->addTab(folderIcon, QStringLiteral("Library"));
        navRow->addWidget(tabs);
        back->setObjectName(QStringLiteral("libraryBack"));
        forward->setObjectName(QStringLiteral("libraryForward"));
        auto* plus = action(nav, "plus", "New tab (Ctrl+T)");
        plus->setObjectName(QStringLiteral("newLibraryTab"));
        navRow->addWidget(plus);
        navRow->addStretch();
        if (!w.explorerCaption_) {
            top->insertWidget(1, nav, 1);
            top->setStretch(3, 0);
        }
        up = action(bar, "arrow-up", "Up one folder (Alt+Up)");
        filter->insertWidget(0, up);
        auto* newFolder = action(bar, "folder-plus", "New folder");
        filter->insertWidget(2, newFolder);
        info = action(bar, "eye", "Preview pane (Alt+P)");
        split = action(bar, {}, "Split view (F6)");
        split->setObjectName(QStringLiteral("splitView"));
        info->setObjectName(QStringLiteral("previewPane"));
        for (auto* b : {info, split}) {
            b->setCheckable(true);
            filter->addWidget(b);
        }
        makeQuickLinks();
        makeSplit();
        connect(back, &QPushButton::clicked, this, [this] { step(true); });
        connect(forward, &QPushButton::clicked, this, [this] { step(false); });
        connect(refresh, &QPushButton::clicked, &w, &MainWindow::refreshGallery);
        connect(up, &QPushButton::clicked, &w, &MainWindow::goUpFolder);
        connect(newFolder, &QPushButton::clicked, &w, &MainWindow::beginNewFolder);
        connect(plus, &QPushButton::clicked, this, &LibraryExplorer::newTab);
        connect(tabs, &QTabBar::currentChanged, this, [this](int index) {
            if (index == active || index < 0) return;
            saveTab();
            activate(index);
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

        toggle = new QPushButton(w.libraryBottom_);
        toggle->setObjectName(QStringLiteral("libraryLayout"));
        toggle->setCheckable(true);
        toggle->setCursor(Qt::PointingHandCursor);
        toggle->setStyleSheet(QStringLiteral("QPushButton { color: palette(text); background: transparent;"
            " padding: 2px 6px; min-height: 18px; border: none; border-radius: 5px; font-size: 12px; }"
            "QPushButton:hover { background: rgba(140,140,150,30); }"));
        static_cast<QHBoxLayout*>(w.libraryBottom_->layout())->insertWidget(0, toggle);
        const auto oldPane = w.folderPane_->styleSheet();
        const auto oldModeButton = w.viewModeGroup_->button(0)->styleSheet();
        const auto oldImport = w.importButton_->styleSheet();
        const auto oldModes = modes->styleSheet();
        const auto oldSort = w.sortButton_->styleSheet();
        const auto oldSearch = w.searchEdit_->styleSheet();
        connect(qApp, &QApplication::paletteChanged, this, [this] {
            QTimer::singleShot(0, this, [this] { applyColors(); });
        });
        const auto switchLayout = [=](bool on) {
            enabled = on;
            lastWidth = -1;
            w.iconList_->setProperty("explorerLayout", on);
            if (!w.explorerCaption_) top->setStretch(top->indexOf(nav), on ? 1 : 0);
            if (!on && splitOpen) split->click();
            toggle->setText(on ? QStringLiteral("Explorer") : QStringLiteral("Classic"));
            toggle->setToolTip(on ? QStringLiteral("Switch to Classic layout") : QStringLiteral("Switch to Explorer layout"));
            nav->setVisible(on);
            title->setVisible(!on);
            for (auto* b : {up, newFolder, info, split}) b->setVisible(on);
            top->setSpacing(on ? 3 : 8);
            filter->setSpacing(on ? 4 : 8);
            layout->setContentsMargins(on ? 10 : 16, on ? 6 : 10, 10, on ? 5 : 10);
            layout->setSpacing(on ? 3 : 8);
            if (w.explorerCaption_) {
                auto* caption = static_cast<QHBoxLayout*>(w.explorerCaption_->layout());
                auto* footer = static_cast<QHBoxLayout*>(w.libraryBottom_->layout());
                // Classic uses this stretch between the label and commands.
                // Explorer needs the whole row for caption dragging.
                top->setStretch(2, on ? 0 : 1);
                w.explorerCaption_->setVisible(on);
                mark->setVisible(!on);
                searchIcon->setVisible(on);
                if (on) {
                    layout->setContentsMargins(0, 0, 0, 5);
                    layout->setSpacing(0);
                    filter->setContentsMargins(10, 0, 10, 0);
                    filter->removeWidget(w.searchEdit_);
                    caption->insertWidget(2, w.searchEdit_);
                    layout->removeWidget(w.crumbHost_);
                    filter->insertWidget(1, w.crumbHost_, 1);
                    filter->insertWidget(2, w.importButton_);
                    nav->setFixedWidth(190);
                    filter->insertWidget(0, nav);
                    footer->insertWidget(0, commands);
                    w.unlockedLocation_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
                    footer->setStretch(footer->indexOf(w.unlockedLocation_), 1);
                    footer->setSpacing(6);
                } else {
                    filter->setContentsMargins(0, 0, 0, 0);
                    caption->removeWidget(w.searchEdit_);
                    filter->removeWidget(nav);
                    filter->removeWidget(w.crumbHost_);
                    filter->removeWidget(w.importButton_);
                    filter->insertWidget(1, w.searchEdit_, 1);
                    layout->addWidget(w.crumbHost_);
                    top->insertWidget(3, w.importButton_);
                    footer->removeWidget(commands);
                    top->insertWidget(4, commands);
                    w.unlockedLocation_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
                    footer->setStretch(footer->indexOf(w.unlockedLocation_), 0);
                    footer->setSpacing(12);
                }
                commands->show();
                w.searchEdit_->show();
                w.updateCaption();
            } else if (on) {
                filter->removeWidget(w.searchEdit_);
                top->insertWidget(3, w.searchEdit_, 1);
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
            w.tagFilterButton_->setMinimumWidth(on ? 105 : 150);
            w.tagFilterButton_->setMaximumWidth(on ? 138 : QWIDGETSIZE_MAX);
            modes->setStyleSheet(on ? QStringLiteral("QWidget#viewModes { background: transparent; border: none; }") : oldModes);
            for (auto* mode : w.viewModeGroup_->buttons()) {
                mode->setStyleSheet(on ? info->styleSheet() : oldModeButton);
                mode->setFixedSize(on ? 30 : 32, on ? 30 : 32);
            }
            w.importButton_->setStyleSheet(on ? QStringLiteral(
                "QPushButton { background: #2672c8; border: none; padding: 0; min-height: 30px; border-radius: 7px; }"
                "QPushButton:hover { background: #2168b8; }"
                "QPushButton:disabled { background: rgba(38, 114, 200, 80); }") : oldImport);
            w.importButton_->setFixedSize(on ? 30 : 36, on ? 30 : 36);
            w.importButton_->setIconSize(on ? QSize(18,18) : QSize(22,22));
            w.sortButton_->setStyleSheet(on ? info->styleSheet() : oldSort);
            w.sortButton_->setMaximumWidth(on ? 32 : QWIDGETSIZE_MAX);

            w.folderPaneLabel_->setText(on ? QStringLiteral("Vault folders") : QStringLiteral("Folders"));
            w.folderPane_->setStyleSheet(on ? oldPane + QStringLiteral(
                "QWidget#folderPane { background: palette(alternate-base); border-right: 1px solid rgba(140,140,150,32); }"
                "QLabel#folderPaneTitle { color: palette(text); font: 600 13px 'Segoe UI'; }"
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
            if (!on) for (int i = 1; i < 7; ++i) w.detailsTree_->showColumn(i);
            applyColors();
            w.updateSortButton();
            w.rebuildBreadcrumb();
            w.layoutLibraryChrome();
        };
        bool initial = QSettings().value(QStringLiteral("gallery/explorer"), true).toBool();
        toggle->setChecked(initial);
        switchLayout(initial);
        connect(toggle, &QPushButton::toggled, this, [switchLayout](bool on) {
            QSettings().setValue(QStringLiteral("gallery/explorer"), on);
            switchLayout(on);
        });
    }

    bool isEnabled() const { return enabled; }

    void applyColors() {
        QPixmap glyph(32, 32);
        glyph.fill(Qt::transparent);
        QPainter p(&glyph);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(w.palette().color(QPalette::Text), 2));
        p.drawRoundedRect(QRectF(3,5,26,22), 3, 3);
        p.drawLine(16, 5, 16, 27);
        p.end();
        split->setIcon(QIcon(glyph));
        if (sidebarButton) {
            glyph.fill(Qt::transparent);
            QPainter side(&glyph);
            side.setRenderHint(QPainter::Antialiasing);
            side.setPen(QPen(w.palette().color(QPalette::Text), 2));
            side.drawRoundedRect(QRectF(3,5,26,22), 3, 3);
            side.drawLine(12, 5, 12, 27);
            side.end();
            sidebarButton->setIcon(QIcon(glyph));
            searchIcon->setIcon(icons::lucide(QStringLiteral("search"), icons::Tone::Quiet));
        }
        const auto style = QStringLiteral(
            "QTreeWidget { background: palette(button); border:none; color: palette(text);"
            " font: 13px 'Segoe UI'; padding: 3px 6px; }"
            "QTreeWidget::item { padding: 3px 6px; min-height: 27px; }"
            "QTreeWidget::item:hover { background: rgba(140,140,150,30); }"
            "QTreeWidget::item:selected { background: rgba(38, 114, 200, 90); color: palette(text); }"
            "QHeaderView, QHeaderView::section { color: palette(text); background: palette(button);"
            " border: none; font: 12px 'Segoe UI'; padding: 7px; }");
        files->setStyleSheet(style);
        w.detailsTree_->setStyleSheet(enabled ? style : QString());
        w.sortButton_->setIcon(enabled ? icons::lucide(QStringLiteral("arrow-up-down")) : QIcon());
    }

    void sync() {
        locations[active].folder = w.currentFolderId_;
        updateTabButtons();
        for (int i = 0; i < tabs->count(); ++i) {
            const auto label = name(locations[i].folder);
            tabs->setTabText(i, QString(label).replace("&","&&"));
            tabs->setTabToolTip(i, label);
        }
        back->setEnabled(!locations[active].back.isEmpty());
        forward->setEnabled(!locations[active].forward.isEmpty());
        up->setEnabled(w.currentFolderId_ != 0);
        if (editFolder) editFolder->setEnabled(w.currentFolderId_ != 0 && !w.pluginFolder_);
        w.searchEdit_->setPlaceholderText(enabled
            ? QStringLiteral("Search %1 (Ctrl+F)").arg(name(w.currentFolderId_))
            : QStringLiteral("Search names or tags"));
    }
    void visit(Id id) {
        if (id == w.currentFolderId_) return;
        auto& current = locations[active];
        current.back.append(w.currentFolderId_);
        if (current.back.size() > 100) current.back.removeFirst();
        current.forward.clear();
    }
    void clear() {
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
        const auto fileIcon = icons::lucide(QStringLiteral("square-pen"), icons::Tone::Quiet);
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
        if (w.explorerCaption_) {
            resizeTitleSearch();
            sidebarButton->setToolTip(w.folderPaneCollapsed_ ? tr("Show sidebar") : tr("Hide sidebar"));
            editFolder->setEnabled(available && w.currentFolderId_ != 0);
            back->parentWidget()->setEnabled(available);
        }
        quick->setVisible(available && !w.folderPaneCollapsed_);
        tabs->parentWidget()->setEnabled(available);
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
                const bool fits = rest >= minName + needed;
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
