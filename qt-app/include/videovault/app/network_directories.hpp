#pragma once

#include <QDateTime>
#include <QMap>
#include <QSet>
#include "in_window_sheet.hpp"
#include <QFuture>
#include <QImage>
#include <QTemporaryDir>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

class QLabel;
class QLineEdit;
class QCheckBox;
class QListWidget;
class QListWidgetItem;

namespace videovault::core { class Vault; }
namespace videovault::app { class ByteSource; class RemoteStreamSource; }

namespace videovault::app {

// A saved network location (WebDAV over HTTPS, or an SMB shared folder on
// Windows). Passwords are never stored in this struct or in QSettings; they
// live in the session map or the OS-protected credential store.
struct NetworkLocation {
    QString id;
    QString name;
    QString protocol;      // "webdav" | "smb"
    QString address;       // normalized base URL / UNC root (including folder)
    QString username;
    bool remember{false};
    bool allowSelfSigned{false};
};

QVector<NetworkLocation> loadNetworkLocations();
bool saveNetworkLocations(const QVector<NetworkLocation>& locations, QString* error = nullptr);

// Session-only password map (UI thread), wiped on vault lock/app exit.
void setNetworkSessionPassword(const QString& id, const QString& password);
bool lookupNetworkPassword(const NetworkLocation& location, QString* password, QString* error = nullptr);
void clearNetworkSessionPasswords();
// OS-protected persistence (DPAPI / Keychain / Secret Service); fails closed.
bool rememberNetworkCredential(const NetworkLocation& location, const QString& password, QString* error = nullptr);
void forgetNetworkCredential(const QString& id);
bool connectSmb(const NetworkLocation& location, const QString& password, QString* error = nullptr);

struct RemoteEntry {
    QString name;
    QString path;          // relative to the location root, '/' separators, no trailing slash
    bool directory{false};
    qint64 size{0};
    QDateTime modified;
    QByteArray version;    // ETag when the server supplies one; never a password
};

// One opened file. The temporary vault owns an encrypted copy and never
// participates in the user's library, sync, or local history.
struct CloudDocument {
    NetworkLocation location;
    RemoteEntry entry;
    QString password;
    QByteArray version;
    bool existing{false};
    std::shared_ptr<core::Vault> vault;
    qint64 id{0};
    QString load(const std::atomic_bool& canceled, const QByteArray* initial = nullptr);
    QString save(const QByteArray& bytes);
    // Notes and text files do not need an encrypted temporary vault: read the
    // bytes through authenticated ranges and save them with If-Match.
    struct Text {
        QString body;
        bool truncated{false};
        bool authRequired{false};
        QString error;
    };
    Text loadText(const std::atomic_bool& canceled, std::uint64_t cap = 2U * 1024U * 1024U);
};

struct RemoteListing {
    QByteArray unverifiedCertificate;
    QMap<QString, QString> vaultNames;
    bool vaultManager{false};
    bool nativeObjects{false};
    bool firstVault{false};
    QByteArray keybox;
    QSet<QString> encryptedKeys;
    QString vaultSession;
    QString path;
    QVector<RemoteEntry> entries;
    bool canManage{false};
    // The server advertises a thumbnail endpoint (for example Mega Vault
    // Network with FFmpeg installed). Absent servers use client-side probes.
    bool thumbnails{false};
    qint64 used{-1};
    qint64 available{-1};
    QString error;
    bool authRequired{false};
};

// Transfer progress reported from a worker thread. The UI marshals it to the
// main thread; no Qt widgets are touched here.
struct TransferProgress {
    QString currentFile;
    int filesDone{0};
    int filesTotal{0};
    qint64 bytesDone{0};
    qint64 bytesTotal{0};
    qint64 currentDone{0};
    qint64 currentTotal{0};
};

// Cooperative cancel/pause shared with long transfers and cloud playback.
struct TransferControl {
    std::shared_ptr<std::atomic_bool> stop;
    std::shared_ptr<std::atomic_bool> paused;
    bool canceled() const { return stop && stop->load(); }
    // Returns false when canceled. Sleeps while paused.
    bool waitIfPaused() const;
};

struct RemoteTransferOutcome {
    bool ok{false};
    bool canceled{false};
    bool authRequired{false};
    QString error;
};

// Result of probing one remote file for listing metadata/thumbnail. The UI
// classifies `head` with the same sniffing used by the local gallery.
struct RemoteProbe {
    bool ok{false};
    bool authRequired{false};
    bool rangeSupported{false};
    QString error;
    QByteArray head;
    QImage image;
    bool imageIsCover{false};
    bool hasMedia{false};
    QString title;
    QString artist;
    QString album;
    qint64 durationMs{0};
    int width{0};
    int height{0};
    QString codec;
};

using TransferProgressFn = std::function<void(const TransferProgress&)>;

RemoteProbe probeRemoteEntry(const NetworkLocation& location, const QString& password,
    const RemoteEntry& entry, int maxEdge, const std::atomic_bool* cancel = nullptr,
    bool fullMetadata = true);
// Cheap range probe: true when the server answers byte ranges with 206.
bool remoteSupportsRanges(const NetworkLocation& location, const QString& password,
    const RemoteEntry& entry, QString* error = nullptr, bool* authRequired = nullptr);
// First bytes through an authenticated range GET (used for sniffing).
QByteArray fetchRemoteRange(const NetworkLocation& location, const QString& password,
    const QString& path, qint64 offset, qint64 length, QString* error = nullptr,
    bool* authRequired = nullptr, bool* rangeHonoured = nullptr);
// One authenticated thumbnail by path, only for servers advertising the
// endpoint. Returns a null image when unsupported.
QImage fetchRemoteThumbnail(const NetworkLocation& location, const QString& password,
    const QString& path, int maxEdge, QString* error = nullptr);

// Unified transfers. Every operation reports bounded progress, honours cancel
// and never deletes a source until the destination has been verified.
RemoteTransferOutcome uploadRemotePaths(const NetworkLocation& location, const QString& password,
    const QString& parent, const QStringList& paths, const QString& newFolder,
    const TransferControl& control, const TransferProgressFn& progress);
RemoteTransferOutcome uploadRemoteVault(const NetworkLocation& location, const QString& password,
    const QString& parent, std::shared_ptr<core::Vault> vault, QVector<qint64> ids,
    const TransferControl& control, const TransferProgressFn& progress, bool move = false);
RemoteTransferOutcome downloadRemoteToFolder(const NetworkLocation& location, const QString& password,
    QVector<RemoteEntry> selected, const QString& destinationFolder,
    const TransferControl& control, const TransferProgressFn& progress, bool move = false);
RemoteTransferOutcome importRemoteToVault(const NetworkLocation& location, const QString& password,
    QVector<RemoteEntry> selected, std::shared_ptr<core::Vault> vault, qint64 folderId,
    const TransferControl& control, const TransferProgressFn& progress, bool move = false);
RemoteTransferOutcome copyRemoteEntries(const NetworkLocation& sourceLocation, const QString& sourcePassword,
    QVector<RemoteEntry> selected, const NetworkLocation& targetLocation, const QString& targetPassword,
    const QString& targetParent, const TransferControl& control, const TransferProgressFn& progress,
    bool move = false);
RemoteTransferOutcome moveRemoteEntry(const NetworkLocation& location, const QString& password,
    const RemoteEntry& entry, const QString& newParent, const QString& newName,
    const TransferControl& control, const TransferProgressFn& progress);
RemoteTransferOutcome deleteRemoteEntries(const NetworkLocation& location, const QString& password,
    QVector<RemoteEntry> selected, bool permanent,
    const TransferControl& control, const TransferProgressFn& progress);
RemoteTransferOutcome saveRemoteFile(const NetworkLocation& location, const QString& password,
    const RemoteEntry& entry, const QString& destination,
    const TransferControl& control, const TransferProgressFn& progress);
QFuture<RemoteTransferOutcome> saveRemoteFileAsync(NetworkLocation location, QString password,
    RemoteEntry entry, QString destination, TransferControl control);
// Persistent mapping/cache directories for network vaults.
QString networkCacheDirectory(const QString& locationId);

// Starts a progressive playback source for one cloud file. Must be called on
// the UI thread (RemoteStreamSource owns its event-loop pump there). WebDAV
// uses authenticated range requests; SMB uses a direct random-access reader.
// The returned source is null when the file cannot be streamed.
struct CloudStream {
    std::shared_ptr<ByteSource> source;
    bool authRequired{false};
    QString error;
};
CloudStream openCloudStream(const NetworkLocation& location, const QString& password,
    const RemoteEntry& entry, qint64 bufferBytes = 16LL * 1024 * 1024);

struct RemoteTransfer {
    bool ok{false};
    bool authRequired{false};
    QString error;
};

// Only the selected roots are passed to the normal vault import worker.
struct NetworkImport {
    std::shared_ptr<QTemporaryDir> staging;
    QStringList sources;
    QString error;
    bool authRequired{false};
};

// Blocking client calls; run them off the UI thread.
RemoteListing createNativeCloud(const NetworkLocation& location, const QString& account,
                                const QString& name, const QByteArray& password, bool first);
RemoteListing openNativeCloud(const NetworkLocation& location, const QString& account,
    const QString& key, QByteArray password, bool initialize = false);
void revokeVaultSession(const NetworkLocation& location, const QString& session);
RemoteListing listRemoteDirectory(const NetworkLocation& location, const QString& path,
    const QString& password);
RemoteTransfer downloadRemoteFile(const NetworkLocation& location, const QString& remotePath,
    const QString& password, const QString& destination);

// Add / Edit / Sign-in dialog. In SignIn mode protocol/address are fixed and
// only the user name, password, trust and remember options are editable.
class NetworkLocationDialog final : public InWindowSheet {
public:
    enum class Mode { Add, Edit, SignIn };
    explicit NetworkLocationDialog(Mode mode, const NetworkLocation& initial,
        const QString& password = {}, QWidget* parent = nullptr);
    [[nodiscard]] NetworkLocation location() const;
    [[nodiscard]] QString password() const;

private:
    void accept();

    Mode mode_;
    NetworkLocation initial_;
    QLineEdit* address_{nullptr};
    QLineEdit* username_{nullptr};
    QLineEdit* password_{nullptr};
    QCheckBox* trustCertificate_{nullptr};
    QLabel* error_{nullptr};
    NetworkLocation result_;
    QString passwordValue_;
};

// Left-pane section: globe/network header, "+" add button and saved locations.
class NetworkPanel final : public QWidget {
    Q_OBJECT
public:
    explicit NetworkPanel(QWidget* parent = nullptr);
    void reload();
    void setVaults(const QString& server, const QMap<QString, QString>& names,
                   const QSet<QString>& unlocked, bool owner);
    void selectVault(const QString& server, const QString& key);
    void clearVaults();
    void setSpace(const QString& id, qint64 used, qint64 available);
    void editLocation(const NetworkLocation& location);
    void removeLocation(const NetworkLocation& location);

signals:
    void locationsChanged();
    void locationChosen(const NetworkLocation& location);
    void vaultChosen(const QString& server, const QString& key);
    void createVaultRequested(const NetworkLocation& location);
    void lockRequested(const QString& server, const QString& key);

private:
    void addLocation();
    void showContextMenu(const QPoint& position);

    struct ServerRows {
        QMap<QString, QString> names;
        QSet<QString> unlocked;
        bool owner{false};
        bool collapsed{false};
    };
    QMap<QString, ServerRows> servers_;
    QListWidget* list_{nullptr};
    QLabel* empty_{nullptr};
};

// Remote directory view: browse, upload, download, open via cache, or import
// into the current library. The main window owns both gallery views.
class NetworkBrowser final : public QObject {
    Q_OBJECT
public:
    explicit NetworkBrowser(QWidget* parent);
    void setLocation(const NetworkLocation& location, const QString& password, const QString& path = {});
    void clear();
    QFuture<NetworkImport> prepareImport(QVector<RemoteEntry> selected,
        std::shared_ptr<std::atomic_bool> canceled, QString downloadFolder = {}) const;
    QFuture<NetworkImport> upload(QString parent, QStringList paths, QString newFolder,
        std::shared_ptr<std::atomic_bool> canceled) const;
    QFuture<NetworkImport> uploadVault(QString parent, std::shared_ptr<core::Vault> vault,
        QVector<qint64> ids, std::shared_ptr<std::atomic_bool> canceled) const;
    static QFuture<NetworkImport> downloadSelection(NetworkLocation location, QString password,
        QVector<RemoteEntry> selected, std::shared_ptr<std::atomic_bool> canceled, QString downloadFolder = {});
    const NetworkLocation& location() const { return location_; }
    enum class TransferKind { Open, Save };
    void startTransfer(TransferKind kind, const RemoteEntry& entry);
    const QVector<RemoteEntry>& entries() const { return entries_; }
    qint64 usedBytes() const { return used_; }
    qint64 availableBytes() const { return available_; }
    bool canManage() const { return canManage_; }
    bool canDelete() const { return canManage_ || location_.protocol == QStringLiteral("smb"); }
    bool hasServerThumbnails() const { return thumbnails_; }
    QByteArray serverVersion(const QString& path) const;
    QFuture<NetworkImport> trash(QVector<RemoteEntry> selected, std::shared_ptr<std::atomic_bool> canceled) const;
    bool loading() const { return listing_; }
    QString error() const { return error_; }

signals:
    void listingChanged();
    void statusChanged(const QString& text, bool error);
    void signInRequested();
    void connected();
    void vaultsAvailable(const QMap<QString, QString>& vaults);

private:
    void finishTransfer(const RemoteTransfer& transfer);
    NetworkLocation location_;
    QString password_;
    QVector<RemoteEntry> entries_;
    QString error_;
    qint64 used_{-1};
    qint64 available_{-1};
    bool canManage_{false};
    bool thumbnails_{false};
    bool listing_{false};
    bool transferring_{false};
    int listGeneration_{0};
    TransferKind transferKind_{TransferKind::Open};
    QString transferDestination_;
    QString transferName_;
};

} // namespace videovault::app
