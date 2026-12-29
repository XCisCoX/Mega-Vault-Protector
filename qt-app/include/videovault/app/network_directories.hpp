#pragma once

#include <QDateTime>
#include <QDialog>
#include <QString>
#include <QVector>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QProgressBar;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;
class QToolButton;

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

struct RemoteListing {
    QString path;
    QVector<RemoteEntry> entries;
    QString error;
    bool authRequired{false};
};

struct RemoteTransfer {
    bool ok{false};
    bool authRequired{false};
    QString error;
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
    void syncProtocolFields();
    void accept() override;

    Mode mode_;
    NetworkLocation initial_;
    QComboBox* protocol_{nullptr};
    QLineEdit* name_{nullptr};
    QLineEdit* address_{nullptr};
    QLineEdit* folder_{nullptr};
    QLineEdit* username_{nullptr};
    QLineEdit* password_{nullptr};
    QCheckBox* remember_{nullptr};
    QCheckBox* allowSelfSigned_{nullptr};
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

signals:
    void locationChosen(const NetworkLocation& location);

private:
    void addLocation();
    void editLocation(const NetworkLocation& location);
    void removeLocation(const NetworkLocation& location);
    void showContextMenu(const QPoint& position);

    QListWidget* list_{nullptr};
    QLabel* empty_{nullptr};
};

// Read-only remote directory view: browse, open via cache, save as, or import
// into the currently open vault folder.
class NetworkBrowser final : public QWidget {
    Q_OBJECT
public:
    explicit NetworkBrowser(QWidget* parent = nullptr);
    void setLocation(const NetworkLocation& location, const QString& password);
    void clear();

signals:
    void togglePaneRequested();
    void backRequested();
    void importRequested(const QString& localPath);
    void signInRequested();
    void connected();

private:
    void resizeEvent(QResizeEvent* event) override;
    void updatePath();
    enum class TransferKind { Open, Save, Import };

    void beginList(const QString& path);
    void populate(const RemoteListing& listing);
    void startTransfer(TransferKind kind, const RemoteEntry* entry);
    void finishTransfer(const RemoteTransfer& transfer);
    void updateActions();
    void setStatus(const QString& text, bool error = false);
    [[nodiscard]] RemoteEntry entryFor(QTreeWidgetItem* item) const;

    NetworkLocation location_;
    QString password_;
    QString currentPath_;
    QString locationLabel_;
    bool listing_{false};
    bool transferring_{false};
    int listGeneration_{0};
    TransferKind transferKind_{TransferKind::Open};
    QString transferDestination_;
    QString transferName_;

    QWidget* commands_{nullptr};
    QWidget* actions_{nullptr};
    QLabel* message_{nullptr};
    QLabel* hint_{nullptr};
    QLabel* pathLabel_{nullptr};
    QLabel* status_{nullptr};
    QTreeWidget* list_{nullptr};
    QPushButton* back_{nullptr};
    QPushButton* up_{nullptr};
    QPushButton* refresh_{nullptr};
    QPushButton* importButton_{nullptr};
    QPushButton* saveButton_{nullptr};
    QProgressBar* busy_{nullptr};
};

} // namespace videovault::app
