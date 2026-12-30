#pragma once

#include <QJsonArray>
#include <QJsonObject>

#include "videovault/app/network_directories.hpp"
#include "videovault/app/sync_state.hpp"

#include <QHash>
#include <QMainWindow>

#include "videovault/app/record_document.hpp"
#include <QStringList>
#include <QVector>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <unordered_set>
#include <utility>
#include <vector>

class QAbstractButton;
class QButtonGroup;
class QDialog;
class QComboBox;
class QDragEnterEvent;
class QResizeEvent;
class QShowEvent;
class QDropEvent;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPixmap;
class QThreadPool;
class QProgressBar;
class QPushButton;
class QThread;
class QStackedWidget;
class QTemporaryDir;
class QTimer;
class QEvent;
class QLocalServer;
class QObject;
class QTreeWidget;
class QTreeWidgetItem;
class QToolButton;

template <typename T>
class QFutureWatcher;

namespace videovault::core {
class Vault;
struct FolderInfo;
struct ThumbnailInfo;
struct TagInfo;
template <typename T>
class Result;
} // namespace videovault::core

namespace videovault::app {

struct VaultOperationResult;
class PlayerWindow;
class MusicWindow;
class PdfWindow;
class RecordWindow;
class SyncEngine;
class SyncPage;
class TagFilterButton;
class SettingsDialog;
class PluginHost;
class MusicPluginPage;
class SoundCloudPage;
class MusicLibraryPage;
class PluginTrackDownloader;
class ExtensionToolsPage;

// Snapshot of tag data loaded off the UI thread for the tag editor dialog.
// Holds every selected video when the user edits tags on a multi-selection;
// video_tags is the tag set shared by ALL of them (the dialog's checked set).
struct TagEditorData {
    std::vector<std::int64_t> video_ids;
    std::vector<core::TagInfo> all_tags;
    std::vector<core::TagInfo> video_tags;
};

class BatchWorker;
class FrostedBar;
class GalleryPreview;
class LibraryExplorer;
class NetworkBrowser;
class NetworkPanel;
class PeerBrowser;
class ShareServer;
struct NetworkLocation;
struct CloudDocument;
struct RemoteEntry;
struct PeerCopyPlan;

class MainWindow final : public QMainWindow {
public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;
    void acceptExternalPaths(const QStringList& paths);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void changeEvent(QEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    bool nativeEvent(const QByteArray& eventType, void* message, long* result) override;

private:
    friend struct GalleryPerformanceTestAccess;
    friend class LibraryExplorer;
    LibraryExplorer* explorer_{nullptr};
    GalleryPreview* galleryPreview_{nullptr};
    void buildInterface();
    QWidget* buildSetupPage();
    QWidget* buildLoginPage();
    QWidget* buildUnlockedPage();

    void selectSetupLocation();
    void selectLoginLocation();
    void beginCreate();
    void beginOpen();
    void beginCloudLogin();
    void finishOperation();
    void beginImport();
    void beginImportFolder();
    void beginImportMany(std::vector<std::filesystem::path> sources, std::int64_t folder_id);
    void beginNetworkImport();
    void importFromShare(QVector<RemoteEntry> selected, std::int64_t destination,
                         const NetworkLocation& location, const QString& password, bool move = false);
    void copySelection(qlonglong clickedId = 0, const QString& clickedPath = {});
    void pasteCopy(std::int64_t destination, const QString& remotePath = {});
    void updateShareSpace(const QString& id, qint64 used, qint64 available);
    void networkMenu(QWidget* anchor);
    void networkTransfer(int command, QStringList sources = {});
    QVector<RemoteEntry> networkSelection(bool* allVisible = nullptr) const;
    void beginImportTree(std::vector<std::filesystem::path> sources, std::int64_t folder_id,
        std::shared_ptr<QTemporaryDir> staging = {});
    void flushExternalImports();
    bool handleExplorerDrag(QObject* watched, QEvent* event);
    void moveItemsToFolder(std::int64_t destination);
    // Rows travel as (kind, signed role) pairs, exactly as the gallery stores
    // them, so a drop moves what the drag carried, not the live selection.
    using GalleryRow = std::pair<int, qlonglong>;
    std::vector<GalleryRow> selectedRows() const;
    void captureDragPayload(bool from_details);
    void clearDragPayload();
    // Returns true when every requested move landed. sourceFolder is where the
    // rows were listed from, so moving them back there is a silent no-op.
    bool moveRowsToFolder(const std::vector<GalleryRow>& rows, std::int64_t destination,
        std::int64_t sourceFolder);
    void selectGalleryRow(int kind, qlonglong role);
    void applyPendingSelection();
    void cutSelection();
    void pasteCutSelection();
    void clearCut();
    void applyCutDimming();
    void goUpFolder();
    // Explorer-style folder pane on the left of both gallery views.
    void rebuildFolderTree();
    void setFolderPaneCollapsed(bool collapsed);
    void highlightDropFolder(std::int64_t folder_id, bool on);
    bool galleryHasFocus() const;
    void beginRestoreSelected();
    void beginExportPackage(std::int64_t only_folder_id = 0);
    void beginImportPackage();
    bool importPackagePath(const QString& path);
    void finishBatch(bool ok, const QString& message, int count);
    void refreshGallery();
    void revealVideo(qlonglong id, const QString& name, qlonglong size,
        qlonglong folderId, qlonglong importedAt);
    void revealFolder(qlonglong id, qlonglong parentId, const QString& name);
    void placeVideoRow(qlonglong id, const QString& name, qlonglong size, qlonglong importedAt);
    void placeFolderRow(qlonglong id, const QString& name);
    void decorateVideo(qlonglong video_id, const QString& name, quint64 originalSize, bool loadThumbnail = true);
    void rememberGalleryThumbnail(qlonglong id, const QPixmap& pixmap);
    QListWidgetItem* galleryIconItem(qlonglong id) const;
    QTreeWidgetItem* galleryTreeItem(qlonglong id) const;
    void galleryTaskFinished();
    void paintGalleryBatch();
    void decorateVisible();
    void recountLibrary();
    // The footer shows the current folder's totals, or the selection while one
    // exists. Both paths go through setFooterSummary so an async listing cannot
    // overwrite a selected-item summary with the folder total.
    void setFooterSummary(const QString& summary);
    void updateSelectionFooter();
    QString selectionFooterText() const;
    void openFolder(std::int64_t folder_id);
    void rebuildBreadcrumb();
    void beginNewFolder();
    void beginRenameFolder(std::int64_t folder_id);
    void beginRemoveFolder(std::int64_t folder_id);
    void beginRenameVideo(std::int64_t video_id);
    void beginMoveSelection(std::int64_t moving_folder_id);
    bool chooseFolder(const QString& title, const std::vector<std::int64_t>& blocked,
        std::int64_t* chosen, const QString& action = {});
    int selectedGalleryKind() const;
    void activateCurrentItem();
    void beginRemoveSelected(bool ask = true);
    void beginChangePassword();
    void finishChangePassword();
    void openSettings();
    void openPluginMusic(const QString& query = QString());
    // The SoundCloud provider owns its page: its API, paging and rights rules
    // differ from the declarative provider, so it is not forced into it.
    void openSoundCloud(const QString& query = QString());
    // The library's own music page: audio items, not a provider search.
    void openMusicLibrary();
    // One footer owned by the main shell, outside the page stack. Music and
    // the gallery borrow it, so changing pages cannot hide or restart audio.
    MusicWindow* ensureMusicPlayer();
    void offerPluginSearchRow();
    // The provider shown as a folder of the library: one mixed root list of
    // album folders and song rows, an album opening as a folder of its tracks,
    // and Back walking one level at a time.
    void ensurePluginPage();
    void enterPluginFolder(const QString& term);
    void leavePluginFolder();
    void rebuildPluginFolder(const QString& problem = QString());
    void armPluginDeadline(const QString& message);
    void openPluginAlbum(int entry);
    bool handlePluginRow(int kind, int entry);
    void enterPluginListView();
    void restorePluginViewMode();
    void ensurePluginDownloads();
    int pluginRowState(const QString& trackId) const;
    void applyPluginRowState(const QString& trackId);
    void syncPluginRowButtons();
    void startPluginDownload(const QString& trackId);
    void updatePluginFolderStatus(int songs, int albums);
    bool pluginFolder_{false};
    QString pluginQuery_;
    QJsonObject pluginCatalogue_;
    // The song rows currently listed, in row order, so a row can be activated.
    std::vector<QJsonObject> pluginRows_;
    // Albums of the root list, and the open album's own state.
    std::vector<QJsonObject> pluginAlbumItems_;
    QJsonArray pluginAlbumTracks_;
    QString pluginAlbumId_;
    QString pluginAlbumName_;
    QString pluginAlbumProblem_;
    bool pluginAlbumPending_{false};
    // Track id -> catalogue object, and the row's download state and progress.
    QHash<QString, QJsonObject> pluginTrackItems_;
    QHash<QString, int> pluginRowPercent_;
    // Download buttons pinned over the visible track rows.
    QVector<QToolButton*> pluginRowButtons_;
    bool pluginViewModeSaved_{false};
    int pluginSavedViewMode_{1};
    // The folder's own deadline: a provider that never answers must not leave
    // the row at "Waiting" for the rest of the session.
    QTimer* pluginDeadline_{nullptr};
    void openExtensionTools(const QString& id = {});
    PluginHost* pluginHost_{nullptr};
    MusicPluginPage* pluginMusic_{nullptr};
    SoundCloudPage* soundCloud_{nullptr};
    MusicLibraryPage* musicLibrary_{nullptr};
    PluginTrackDownloader* pluginDownloads_{nullptr};
    QToolButton* pluginMusicButton_{nullptr};
    ExtensionToolsPage* extensionTools_{nullptr};
    QToolButton* extensionToolsButton_{nullptr};
    void openSync();
    void closeSync();
    void openNetworkById(const QString& id, const QString& path = {}, bool record = true);
    void openNetworkFolder(const QString& path);
    void renderNetworkGallery();
    void activateRemoteEntry(const QString& path, bool folder);
    void openNetworkLocation(const NetworkLocation& location, const QString& path = {}, bool record = true);
    void updateVaultList(const QString& server);
    void openCloudVault(const QString& server, const QString& key, const QString& path = {}, bool record = true);
    void lockCloudVault(const QString& server, const QString& key);
    void clearCloudSessions();
    QString vaultNavigationId() const;
    void unlockServerVault(const NetworkLocation& location, const QString& account,
        const QString& key, const QString& name, std::function<void(QString)> onUnlocked,
        const QString& message = {});
    bool promptNetworkSignIn(NetworkLocation& location, QString* password);
    void leaveNetworkMode();

    // The running build against the newest GitHub release, the same check the
    // phone runs when its library opens. The whole flow is off the UI thread.
    void configureUpdateChecks();
    void beginUpdateCheck(bool manual = false);
    void beginUpdateInstall(bool automatic = false);
    void setUpdateProgress(qint64 done, qint64 total);
    void offerUpdateRestart();
    void prepareCloudFile(const RemoteEntry& entry, bool open, QByteArray initial = {},
                          bool forceDownload = false);
    void scheduleCloudPreview();
    std::shared_ptr<CloudDocument> cloudDestination(const QString& name);
    void decorateCloudVisible();
    void pumpCloudThumbnails();
    void ensureCloudThumbnail(const RemoteEntry& entry, bool priority);
    void applyCloudProbeResult(const RemoteEntry& entry, const QString& key,
        const RemoteProbe& probe, const QPixmap& pixmap);
    void beginCloudMusic(const RemoteEntry& entry);
    void beginCloudPlayback(const RemoteEntry& entry);
    void beginCloudImage(const RemoteEntry& entry);
    void beginCloudFallback(const RemoteEntry& entry, QByteArray initial = {});
    void stepCloudPlayback(int delta);
    PlayerWindow* ensureCloudPlayerWindow();
    void beginCloudRename(const RemoteEntry& entry);
    void beginCloudSaveAs(const RemoteEntry& entry);
    void beginCloudSystemOpen(const RemoteEntry& entry);
    void enqueueCloudTransfer(const QString& title, const QString& direction,
        const QString& source, const QString& destination,
        std::function<RemoteTransferOutcome(const TransferControl&, const TransferProgressFn&)> run,
        std::function<void()> onDone = {});
    void applyTransferProgress(quint64 id, const TransferProgress& progress);
    void finishCloudTransfer(quint64 id, const RemoteTransferOutcome& outcome);
    void scheduleTransfersRefresh();
    void beginPlayback(std::int64_t video_id, const QString& fallbackTitle = {},
                       std::shared_ptr<CloudDocument> cloud = {});
    void beginMusic(std::int64_t video_id, std::shared_ptr<CloudDocument> cloud = {});
    void beginPdf(std::int64_t video_id, const QString& title, bool previous, bool next, std::shared_ptr<CloudDocument> cloud = {});
    void closePdf();
    // A note is a plain text item, edited in the in-window sheet.
    void beginNewNote();
    void beginText(std::int64_t video_id, const QString& title, std::shared_ptr<CloudDocument> cloud = {});
    // Returns false when the reader stays open.
    bool closeText(bool force = false);
    void saveOpenText(bool closeAfter);
    void placeTransferPanel();
    // A record is a key/value item, edited in its own window.
    void beginNewRecord();
    // "New from template": the same entry point as New record, with the structure
    // filled in. The templates are the built-ins plus the user's own template items.
    void beginNewRecordFromTemplate();
    void showTemplateChooser(const QVector<QPair<QString, RecordEntry>>& choices);
    void createRecordItem(const QString& title, const QByteArray& bytes);
    void beginRecord(std::int64_t video_id, const QString& title, std::shared_ptr<CloudDocument> cloud = {});
    void closeRecord();
    void stepPlayback(int delta);
    void embedPlayer();
    void popPlayer();
    void embedPdf();
    void popPdf();
    void restoreGalleryFocus();
    std::int64_t selectedVideoId() const;
    std::vector<std::int64_t> selectedVideoIds() const;
    void setViewMode(int index);
    void applyGallerySort(int key);
    void sortGalleryItems();
    void scheduleGallerySort();
    void showGallerySortIndicator();
    void updateSortButton();
    void layoutLibraryChrome();
    void applyGalleryColumnPreferences();
    void showGalleryColumnsMenu(const QPoint& global_position);
    void refreshTagFilter();
    void beginEditTags(const std::vector<std::int64_t>& video_ids);
    void finishEditTags();
    void showGalleryContextMenu(const QPoint& position);
    void setBusy(bool busy);
    void showSetup();
    void showLogin(const std::filesystem::path& path);
    void showUnlocked();
    void openShare();
    void ensureShareServer();
    void approvePeer(const QString& phone, std::function<void(bool)> answer);
    void finishPeerApproval(bool allow);
    void peerChanged();
    bool peerLinked() const;
    void openPeerBrowser();
    void closePeerBrowser();
    void dismissPeerBrowser();
    void beginCopyFromPeer(std::shared_ptr<PeerCopyPlan> plan);
    void pumpPeerCopies();
    void showTransfers();
    void refreshTransfers();
    void notePeerCopyFinished(bool ok, const QString& message);
    struct CloudState;
    std::unique_ptr<CloudState> cloudState_;
    // Ordinary Lock: stops sharing, wipes the keys and closes the database.
    // When a phone is connected the user is asked to choose explicitly between
    // this and the privacy screen; the privacy screen is never silent.
    void lockVault();
    // Screen-only lock: hides the library while sharing stays up. Reached only
    // through lockVault()'s explicit "keep sharing" choice.
    void enterPrivacyScreen(const std::filesystem::path& root);
    void resetAutoLock();
    void setError(QLabel* label, const QString& message);
    void showStatus(const QString& message, bool problem);
    void showNotice(const QString& message);

    QWidget* captionBar_{nullptr};
    QWidget* explorerCaption_{nullptr};
    void addCaptionButtons(QWidget* host, QHBoxLayout* row);
    void updateCaption();
    bool frameReady_{false};
    QStackedWidget* contentStack_{nullptr};
    QStackedWidget* pages_{nullptr};
    QWidget* setupPage_{nullptr};
    QWidget* loginPage_{nullptr};
    QWidget* unlockedPage_{nullptr};

    QLineEdit* setupLocation_{nullptr};
    QLineEdit* setupPassword_{nullptr};
    QLineEdit* setupConfirmation_{nullptr};
    QComboBox* securityProfile_{nullptr};
    QLabel* setupError_{nullptr};
    QPushButton* createButton_{nullptr};

    QLineEdit* loginLocation_{nullptr};
    QLineEdit* loginPassword_{nullptr};
    QLabel* loginError_{nullptr};
    // Shown only after the user explicitly chose "hide the screen, keep
    // sharing": the vault is still unlocked in this process, so the lock screen
    // must say so instead of pretending the keys were wiped.
    QWidget* privacyBanner_{nullptr};
    QLabel* privacyBannerText_{nullptr};
    QPushButton* privacyLockButton_{nullptr};
    bool privacyScreenActive_{false};
    // False while the idle auto-lock runs: an unattended lock must not wait on
    // a dialog, so it always takes the hard-lock path.
    bool interactiveLock_{true};
    QWidget* loginLocationRow_{nullptr};
    QLineEdit* cloudAddress_{nullptr};
    QLineEdit* cloudFingerprint_{nullptr};
    QWidget* cloudFields_{nullptr};
    QWidget* cloudPage_{nullptr};
    bool cloudLogin_{false};
    QPushButton* unlockButton_{nullptr};

    QLabel* unlockedLocation_{nullptr};
    QLabel* galleryStatus_{nullptr};
    QLabel* emptyState_{nullptr};
    QLabel* notice_{nullptr};
    QTimer* noticeTimer_{nullptr};
    QPushButton* importButton_{nullptr};
    // Folder import is the same button: the Add popup offers both.
    QPushButton* importFolderButton_{nullptr};
    QWidget* crumbHost_{nullptr};
    QHBoxLayout* crumbLayout_{nullptr};
    std::int64_t currentFolderId_{0};
    // The templates store folder, recorded when the library is listed and then dropped from
    // folders_, so nothing that walks the library ever sees it. 0 means "not there yet".
    std::int64_t templateFolderId_{0};
    std::vector<std::filesystem::path> pendingExternal_;
    // .mvpk files handed over by the shell file association, kept apart from
    // media imports because they unlock and import as packages.
    QStringList pendingPackageExternal_;
    QLocalServer* importServer_{nullptr};
    std::int64_t dropHighlight_{-1};
    std::vector<core::FolderInfo> folders_;
    QPushButton* settingsButton_{nullptr};
    SettingsDialog* settingsPage_{nullptr};
    QToolButton* shareButton_{nullptr};
    // Update offer: the release GitHub reported, shown as an icon in the library
    // bar only once a newer version exists. updatePayload_ holds the unpacked
    // folder while the user decides whether to restart into it.
    QToolButton* updateButton_{nullptr};
    QTimer* updateCheckTimer_{nullptr};
    bool updateChecking_{false};
    bool updateInstalling_{false};
    bool updateChannelBeta_{false};
    QString updateStatus_;
    QString updateVersion_;
    QString updateUrl_;
    qint64 updateSize_{0};
    QString updatePayload_;
    QComboBox* viewModeCombo_{nullptr};
    QButtonGroup* viewModeGroup_{nullptr};
    QComboBox* tileSizeCombo_{nullptr};
    QPushButton* sortButton_{nullptr};
    int sortKey_{0};
    bool sortAscending_{true};
    bool sortingGallery_{false};
    bool gallerySortAgain_{false};
    bool gallerySortQueued_{false};
    TagFilterButton* tagFilterButton_{nullptr};
    QLineEdit* searchEdit_{nullptr};
    QStackedWidget* galleryStack_{nullptr};
    QTreeWidget* detailsTree_{nullptr};
    QListWidget* iconList_{nullptr};
    // Folder pane: the tree and its narrow collapse strip, positioned by
    // layoutLibraryChrome. expandedFolders_ survives every refresh so a rebuilt
    // tree opens the same way.
    QWidget* folderPane_{nullptr};
    NetworkPanel* networkPanel_{nullptr};
    NetworkBrowser* networkBrowser_{nullptr};
    bool networkMode_{false};
    QString activeNetworkId_;
    QString activeNetworkName_;
    QString activeNetworkPath_;
    QString activeNetworkPassword_;
    bool networkRememberSaved_{false};
    QLabel* folderPaneLabel_{nullptr};
    QPushButton* folderPaneToggle_{nullptr};
    QTreeWidget* folderTree_{nullptr};
    bool folderPaneCollapsed_{false};
    std::unordered_set<std::int64_t> expandedFolders_;
    // Captured when a gallery drag starts, consumed by the next drop.
    std::vector<GalleryRow> dragPayload_;
    bool dragPayloadValid_{false};
    QStringList cloudDragPaths_;
    // Bit mask of detail-view columns the user chose to hide (bits 1..6;
    // Name stays visible so a row is always identifiable).
    int hiddenGalleryColumns_{0};
    // Pending Ctrl+X rows. Kept here, never on the OS clipboard.
    std::vector<GalleryRow> cutItems_;
    // Folder the cut rows were listed from, so pasting them back there is a no-op.
    std::int64_t cutFolderId_{0};
    // Rows to re-select once the post-move refresh has painted them.
    std::vector<GalleryRow> pendingSelection_;
    QTimer* dragExpandTimer_{nullptr};
    std::int64_t dragExpandFolder_{0};
    QProgressBar* progressBar_{nullptr};
    PlayerWindow* playerWindow_{nullptr};
    MusicWindow* musicWindow_{nullptr};
    PdfWindow* pdfWindow_{nullptr};
    RecordWindow* recordWindow_{nullptr};
    // In-window text reader/editor: the page plus the item it belongs to.
    QWidget* textPage_{nullptr};
    std::int64_t openTextId_{0};
    std::int64_t openTextFolderId_{0};
    QString openTextTitle_;
    bool openTextTruncated_{false};
    bool openTextBusy_{false};
    bool closeTextAfterSave_{false};
    bool lockAfterTextSave_{false};
    // Pixmaps and probed metadata for the open vault. Moving a file only
    // updates a row; painting the folder again must not reopen every package.
    struct GalleryCache;
    std::unique_ptr<GalleryCache> galleryCache_;
    QLabel* statusCountLabel_{nullptr};
    // Folder total last reported by a listing/recount; the label falls back to
    // this whenever nothing is selected.
    QString footerSummary_;
    FrostedBar* libraryTop_{nullptr};
    FrostedBar* libraryBottom_{nullptr};
    QStringList tagFilterNames_;
    QString searchText_;
    // Label for the in-progress batch status text ("Importing"/"Restoring").
    QString batchLabel_;
    // Monotonic epochs: refreshGallery/refreshTagFilter bump their own counter;
    // async snapshots capture it at start and are DISCARDED when they land on
    // a stale epoch. This stops a pre-delete snapshot from resurrecting a
    // removed video after the remove's own refresh finished. Two counters so
    // the tag filter and the gallery don't invalidate each other when they
    // run as part of the same refresh cycle.
    std::uint64_t galleryGeneration_{0};
    struct PendingGalleryVideo {
        std::int64_t id{0};
        QString name;
        std::uint64_t size{0};
        std::int64_t importedAt{0};
        QString tags;
    };
    // Rows still waiting to be inserted. The first screen is shown before the rest.
    std::vector<PendingGalleryVideo> galleryQueue_;
    std::size_t galleryQueueIndex_{0};
    std::uint64_t galleryPaintGeneration_{0};
    std::unordered_set<std::int64_t> decoratedIds_;
    int sortProbeCursor_{0};
    int galleryTasksInFlight_{0};
    std::size_t galleryResidentLimit_{128};
    QThreadPool* galleryPool_{nullptr};
    std::unordered_set<std::int64_t> metadataRequested_;
    // True while refreshGallery is rebuilding the rows. Arrivals during that
    // window are kept and merged into the snapshot, so a late list cannot
    // wipe a file that landed after the list was read.
    bool galleryListing_{false};
    struct ArrivedVideo {
        qlonglong id{0};
        QString name;
        qlonglong size{0};
        qlonglong folderId{0};
        qlonglong importedAt{0};
    };
    struct ArrivedFolder {
        qlonglong id{0};
        qlonglong parentId{0};
        QString name;
    };
    std::vector<ArrivedVideo> pendingVideos_;
    std::vector<ArrivedFolder> pendingFolders_;
    std::uint64_t tagGeneration_{0};
    QTimer* autoLockTimer_{nullptr};
    QTimer* searchTimer_{nullptr};
    // Batch worker thread: imports/restores run off the UI thread and report
    // progress through queued signals (never blocks the UI, no polling).
    QThread* batchThread_{nullptr};
    BatchWorker* batchWorker_{nullptr};
    bool batchBusy_{false};
    std::shared_ptr<std::atomic_bool> networkImportStop_;
    std::int64_t networkImportTarget_{0};
    bool peerCopyActive_{false};
    struct TransferJob {
        quint64 id{0};
        enum class Kind { Peer, Cloud } kind{Kind::Cloud};
        QString title;
        QString direction;
        QString source;
        QString destination;
        QString currentFile;
        QSet<QString> vaults;
        int filesDone{0};
        int filesTotal{0};
        qint64 bytesDone{0};
        qint64 bytesTotal{0};
        int percent{0};
        enum State { Waiting, Running, Paused, Done, Failed, Canceled } state{Waiting};
        QString error;
        bool retryable{false};
        std::shared_ptr<PeerCopyPlan> plan;
        std::shared_ptr<std::atomic_bool> stop;
        std::shared_ptr<std::atomic_bool> paused;
        std::function<RemoteTransferOutcome(const TransferControl&, const TransferProgressFn&)> run;
        std::function<void()> onDone;
        qint64 startedAt{0};
        qint64 lastAt{0};
        qint64 lastBytes{0};
        qint64 speedBps{0};
    };
    std::vector<TransferJob> transfers_;
    quint64 transferSerial_{1};
    QTimer* transferRefreshTimer_{nullptr};
    QWidget* transferPanel_{nullptr};
    QWidget* approvalVeil_{nullptr};
    std::function<void(bool)> pendingPeerAnswer_;
    QWidget* transferHost_{nullptr};
    QPushButton* transfersButton_{nullptr};
    QFutureWatcher<std::shared_ptr<VaultOperationResult>>* watcher_{nullptr};
    QFutureWatcher<std::shared_ptr<core::Result<bool>>>* adminWatcher_{nullptr};
    QFutureWatcher<std::shared_ptr<TagEditorData>>* tagEditorWatcher_{nullptr};
    // Shared so worker threads can hold the vault alive during import/list.
    std::shared_ptr<core::Vault> vault_;
    SyncEngine* syncEngine_{nullptr};
    SyncPage* syncPage_{nullptr};
    // Derived from the vault password at unlock and never written anywhere:
    // the package password shared by this vault's devices, and the key that
    // seals this device's sync state (token and record map). Wiped on lock.
    sync::Keys syncKeys_;
    // Declared after the vault so sharing stops before the vault is destroyed.
    std::unique_ptr<ShareServer> shareServer_;
    // The swapped phone's library, while it is open. Deletes itself on close.
    PeerBrowser* peerBrowser_{nullptr};
};

} // namespace videovault::app
