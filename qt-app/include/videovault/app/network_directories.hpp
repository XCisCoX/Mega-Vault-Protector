#pragma once

#include <QDateTime>
#include <QDialog>
#include <QFuture>
#include <QTemporaryDir>
#include <atomic>
#include <memory>
#include <QString>
#include <QVector>
#include <QWidget>

class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;

namespace videovault::core { class Vault; }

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
};

struct RemoteListing {
    QString path;
    QVector<RemoteEntry> entries;
    bool canManage{false};
    qint64 used{-1};
    qint64 available{-1};
    QString error;
    bool authRequired{false};
};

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
RemoteListing listRemoteDirectory(const NetworkLocation& location, const QString& path,
    const QString& password);
RemoteTransfer downloadRemoteFile(const NetworkLocation& location, const QString& remotePath,
    const QString& password, const QString& destination);

// Add / Edit / Sign-in dialog. In SignIn mode protocol/address are fixed and
// only the user name, password, trust and remember options are editable.
class NetworkLocationDialog final : public QDialog {
public:
    enum class Mode { Add, Edit, SignIn };
    explicit NetworkLocationDialog(Mode mode, const NetworkLocation& initial,
        const QString& password = {}, QWidget* parent = nullptr);
    [[nodiscard]] NetworkLocation location() const;
    [[nodiscard]] QString password() const;

private:
    void accept() override;

    Mode mode_;
    NetworkLocation initial_;
    QLineEdit* address_{nullptr};
    QLineEdit* username_{nullptr};
    QLineEdit* password_{nullptr};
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
    void setSpace(const QString& id, qint64 used, qint64 available);
    void editLocation(const NetworkLocation& location);
    void removeLocation(const NetworkLocation& location);

signals:
    void locationsChanged();
    void locationChosen(const NetworkLocation& location);

private:
    void addLocation();
    void showContextMenu(const QPoint& position);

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
    QFuture<NetworkImport> trash(QVector<RemoteEntry> selected, std::shared_ptr<std::atomic_bool> canceled) const;
    bool loading() const { return listing_; }
    QString error() const { return error_; }

signals:
    void listingChanged();
    void statusChanged(const QString& text, bool error);
    void signInRequested();
    void connected();

private:
    void finishTransfer(const RemoteTransfer& transfer);
    NetworkLocation location_;
    QString password_;
    QVector<RemoteEntry> entries_;
    QString error_;
    qint64 used_{-1};
    qint64 available_{-1};
    bool canManage_{false};
    bool listing_{false};
    bool transferring_{false};
    int listGeneration_{0};
    TransferKind transferKind_{TransferKind::Open};
    QString transferDestination_;
    QString transferName_;
};

} // namespace videovault::app
