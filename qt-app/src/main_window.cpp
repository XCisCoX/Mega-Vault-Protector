#include "videovault/app/app_update.hpp"
#include "videovault/app/batch_worker.hpp"
#include "videovault/app/sync_engine.hpp"
#include "videovault/app/sync_page.hpp"
#include "videovault/app/glass.hpp"
#include "videovault/app/main_window.hpp"
#include "videovault/app/gallery_preview.hpp"
#include "videovault/app/library_explorer.hpp"
#include "videovault/app/tag_marker.hpp"

#include "videovault/app/caps_lock.hpp"
#include "videovault/app/icons.hpp"
#include "videovault/app/music_window.hpp"
#include "videovault/app/soundcloud_page.hpp"
#include "videovault/app/peer_browser.hpp"
#include "videovault/app/peer_link.hpp"
#include "videovault/app/in_window_sheet.hpp"
#include "videovault/app/pdf_window.hpp"
#include "videovault/app/player_window.hpp"
#include "videovault/app/record_document.hpp"
#include "videovault/app/record_window.hpp"
#include "videovault/app/music_library.hpp"
#include "videovault/app/network_directories.hpp"
#include "videovault/app/proxy_settings.hpp"
#include "videovault/app/settings_dialog.hpp"
#include "videovault/app/plugin_host.hpp"
#include "videovault/app/plugin_tools.hpp"
#include "videovault/app/tag_filter_button.hpp"
#include "videovault/app/theme.hpp"
#include "videovault/app/secure_input.hpp"
#include "videovault/app/share_server.hpp"
#include "videovault/core/vault.hpp"

#include <algorithm>
#include <cstring>
#include <functional>
#include <limits>
#include <unordered_map>
#include <unordered_set>

#include <QtConcurrent/QtConcurrentRun>

#include <QAction>
#include <QAbstractButton>
#include <QButtonGroup>
#include <QBuffer>
#include <QApplication>
#include <QMouseEvent>
#include <QDrag>
#include <QWheelEvent>
#include "linux_window.hpp"
#include <QImage>
#include <QGuiApplication>
#include <QScreen>
#include <QSignalBlocker>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QComboBox>
#include <QCryptographicHash>
#include <QCursor>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QStandardPaths>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QEvent>
#include "videovault/app/window_file_picker.hpp"
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QFormLayout>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QInputDialog>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLineEdit>
#include <QDateTime>
#include <QListView>
#include <QListWidget>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QLinearGradient>
#include <QLinearGradient>
#include <QPen>
#include <QPixmap>
#include <QResizeEvent>
#include <QShowEvent>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QPlainTextEdit>
#include <QTextCursor>
#include <QProgressBar>
#include <QPointer>
#include <QMessageBox>
#include <QPushButton>
#include <QToolButton>
#include <QScrollBar>
#include <QSet>
#include <QScrollArea>
#include <QSettings>
#include <QStackedWidget>
#include <QThread>
#include <QEasingCurve>
#include <QGraphicsOpacityEffect>
#include <QPropertyAnimation>
#include <QScopedValueRollback>
#include <QTimer>
#include <QShortcut>
#include <QtMath>
#include <QRandomGenerator>
#include <QAbstractSlider>
#include <QUrl>
#include <QDesktopServices>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWidget>

#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")
#endif

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <mutex>
#include <deque>
#include <QThreadPool>
#include <string>
#include <utility>

namespace videovault::app {

struct FileIdentity {
    QString label;
    // 0 cannot be opened, 1 video or picture, 2 audio, 3 PDF, 4 plain text.
    int route{0};
};

struct CloudPreview {
    std::shared_ptr<CloudDocument> document;
    FileIdentity identity;
    core::MediaInfo media;
    QImage thumbnail;
    QString error;
};

struct MainWindow::GalleryCache {
    std::shared_ptr<CloudDocument> textDocument;
    std::shared_ptr<CloudDocument> previewDocument;
    std::shared_ptr<std::atomic_bool> previewStop;
    QString pendingPreview;
    bool openAfterPreview{false};
    int selectionRevision{0};
    // This clipboard is scoped to one unlock session. No file data or passwords.
    QVector<qint64> copiedLocal;
    QVector<RemoteEntry> copiedRemote;
    NetworkLocation copySource;
    bool copiedRemoteCut{false};
    QHash<QString, QPair<qint64, qint64>> space;
    std::unordered_map<std::int64_t, QPixmap> thumbs;
    std::deque<std::int64_t> thumbOrder;
    std::unordered_map<std::int64_t, QListWidgetItem*> iconRows;
    std::unordered_map<std::int64_t, QTreeWidgetItem*> treeRows;
    std::unordered_map<std::int64_t, core::MediaInfo> media;
    std::unordered_map<std::int64_t, FileIdentity> kinds;
    // PDFs whose first page was already read or saved this session.
    std::unordered_set<std::int64_t> pdfThumbs;
};

struct MainWindow::CloudState {
    struct Server {
        NetworkLocation location;
        QMap<QString, QString> names;
        QSet<QString> encrypted;
        QMap<QString, QString> sessions;
        bool owner{false};
        bool firstVault{false};
    };
    QMap<QString, Server> servers;
    bool showingVaults{false};
    QString vaultKey;
    QString copiedVaultKey;
    QString copiedVaultName;
    QString accountPassword;
    quint64 unlockGeneration{0};
    struct PathState {
        QString key;
        QPixmap pixmap;
        RemoteProbe probe;
        FileIdentity identity;
        bool identityReady{false};
        bool requested{false};
        bool finished{false};
    };
    QHash<QString, PathState> rows;
    QStringList queue;
    QSet<QString> queued;
    QSet<QString> inFlight;
    int active{0};
    std::uint64_t generation{0};
    std::shared_ptr<std::atomic_bool> cancel;
    QHash<QString, QPixmap> memory;
    std::deque<QString> memoryOrder;
    QStringList loadedOrder;
    QThreadPool* pool{nullptr};
    int diskWrites{0};
    CloudState() {
        // Concurrency is bounded by CloudState::active; borrowing the global
        // pool avoids waiting on a network read during app shutdown.
        pool = QThreadPool::globalInstance();
    }
};

namespace {

constexpr int kSetupPage = 0;
constexpr int kLoginPage = 1;
constexpr int kUnlockedPage = 2;
// Gallery item kinds (Qt::UserRole + 12).
constexpr int kKindPhone = 3;
constexpr int kKindNetwork = 9;
constexpr int kKindRemoteFolder = 10;
constexpr int kKindRemoteFile = 11;
constexpr int kRemotePathRole = Qt::UserRole + 24;
constexpr int kNetworkIdRole = Qt::UserRole + 23;
constexpr int kShareUsageRole = Qt::UserRole + 25;

bool isSharedLibrary(int kind) {
    return kind == kKindPhone || kind == kKindNetwork || kind == kKindRemoteFolder || kind == kKindRemoteFile;
}

bool isImageFileName(const QString& name) {
    const QString suffix = QFileInfo(name).suffix().toLower();
    static const QStringList kImages = {
        QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("png"),
        QStringLiteral("webp"), QStringLiteral("bmp"), QStringLiteral("gif"),
        QStringLiteral("heic"), QStringLiteral("heif"), QStringLiteral("tif"),
        QStringLiteral("tiff"),
    };
    return kImages.contains(suffix);
}

QString cloudEntryKey(const QString& locationId, const RemoteEntry& entry) {
    return locationId + QLatin1Char('\n') + entry.path + QLatin1Char('\n')
        + QString::number(entry.size) + QLatin1Char('\n')
        + QString::fromLatin1(entry.version) + QLatin1Char('\n')
        + QString::number(entry.modified.toMSecsSinceEpoch());
}

#ifdef Q_OS_WIN
QString cloudDiskCacheFile(const QString& locationId, const QString& key) {
    const QString dir = QDir(networkCacheDirectory(locationId)).filePath(QStringLiteral("thumbs"));
    QDir().mkpath(dir);
    const QString name = QString::fromLatin1(
        QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha256).toHex());
    return QDir(dir).filePath(name + QStringLiteral(".bin"));
}

QImage loadCloudDiskThumbnail(const QString& locationId, const QString& key) {
    if (!QSettings().value(QStringLiteral("network/thumbnailCache"), true).toBool()) return {};
    const QString path = cloudDiskCacheFile(locationId, key);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    const QByteArray sealed = file.readAll();
    if (sealed.isEmpty() || sealed.size() > 4 * 1024 * 1024) return {};
    bool ok = false;
    QByteArray plain = unsealNetworkCredentialStore(sealed, &ok);
    if (!ok || plain.isEmpty()) return {};
    QImage image;
    image.loadFromData(plain, "PNG");
    return image;
}

void storeCloudDiskThumbnail(const QString& locationId, const QString& key, const QImage& image) {
    if (image.isNull() || !QSettings().value(QStringLiteral("network/thumbnailCache"), true).toBool()) return;
    QByteArray encoded;
    QBuffer buffer(&encoded);
    buffer.open(QIODevice::WriteOnly);
    if (!image.save(&buffer, "PNG") || encoded.isEmpty()) return;
    buffer.close();
    bool ok = false;
    const QByteArray sealed = sealNetworkCredentialStore(encoded, &ok);
    if (!ok || sealed.isEmpty()) return;
    QFile file(cloudDiskCacheFile(locationId, key));
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) file.write(sealed);
}
#endif

QImage loadCloudDiskThumbnailSafe(const QString& locationId, const QString& key) {
#ifdef Q_OS_WIN
    return loadCloudDiskThumbnail(locationId, key);
#else
    Q_UNUSED(locationId)
    Q_UNUSED(key)
    return {};
#endif
}

void storeCloudDiskThumbnailSafe(const QString& locationId, const QString& key, const QImage& image) {
#ifdef Q_OS_WIN
    storeCloudDiskThumbnail(locationId, key, image);
#else
    Q_UNUSED(locationId)
    Q_UNUSED(key)
    Q_UNUSED(image)
#endif
}
// The library's search offers "Search <provider> for ..." as an entry that
// opens the music provider with those results.
constexpr int kKindPluginSearch = 4;
constexpr int kKindPluginBack = 5;
// A song from the provider: the library's own music row plus a Download button.
constexpr int kKindPluginEntry = 7;
// An album from the provider: a folder row that opens like any other folder.
constexpr int kKindPluginAlbum = 8;
// Provider rows carry three extra roles: the row's download state (0 = the row
// is not a track), the artist · duration line, and the provider track id.
constexpr int kRowStateRole = Qt::UserRole + 18;
constexpr int kRowSubtitleRole = Qt::UserRole + 19;
constexpr int kRowTrackIdRole = Qt::UserRole + 20;
// The Download button the provider folder pins over each track row's right
// edge, and the room the row delegate leaves for it.
constexpr int kRowButtonWidth = 104;
constexpr int kRowButtonHeight = 24;
constexpr int kRowButtonReserve = kRowButtonWidth + 22;
// Set on a gallery row while it is cut (Ctrl+X). The delegate fades the row.
constexpr int kCutDimRole = Qt::UserRole + 17;
// 0 means the vault stays unlocked until Lock is pressed. Five minutes is the
// default, matching the previous fixed timer.
int autoLockMilliseconds() {
    const int minutes = QSettings().value(QStringLiteral("security/autoLockMinutes"), 5).toInt();
    if (minutes <= 0) {
        return 0;
    }
    return minutes * 60 * 1000;
}

std::filesystem::path pathFromText(const QString& text) {
    return std::filesystem::path(text.trimmed().toStdWString());
}

QString textFromPath(const std::filesystem::path& path) {
    return QString::fromStdWString(path.wstring());
}

// The sync keys come from the vault password, so they are derived while it is
// still in the worker's hand; only the derived keys leave this function, never
// the password. A failure here leaves sync locked and does not block the vault.
sync::Keys deriveSyncKeys(const std::filesystem::path& root, const core::Secret& password) {
    try {
        const QString folder = textFromPath(root);
        // password.view() is read straight out of locked memory: no QString or
        // QByteArray copy of the vault password is created here.
        return sync::deriveKeysFromBytes(SyncEngine::stateDirectoryFor(folder), password.view());
    } catch (...) {
        return {};
    }
}

QPixmap scaledIcon(const char* resource, const int side) {
    QPixmap source(QString::fromLatin1(resource));
    if (source.isNull() || side <= 0) {
        return {};
    }
    return source.scaled(side, side, Qt::KeepAspectRatio, Qt::SmoothTransformation);
}

// The update glyph: the download arrow the phone shows in its library header.
// Drawn here (like the cloud browser's green tick) so the button needs no asset.
// What the background update check found, handed back through a QFutureWatcher.
struct UpdateCheckOutcome {
    QString version;
    QString url;
    QString error;
    qint64 size{0};
};

// What a finished download/unpack produced: the folder to install from, or why
// it did not get that far.
struct UpdateInstallOutcome {
    QString payload;
    QString error;
};

QPixmap tintedIcon(const QPixmap& source, const QColor& color) {
    if (source.isNull()) {
        return {};
    }
    QPixmap plate(source.size());
    plate.fill(Qt::transparent);
    QPainter painter(&plate);
    painter.drawPixmap(0, 0, source);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(plate.rect(), color);
    return plate;
}


QPixmap musicPlaceholder(const int side) {
    // A track row's art plate is painted from the palette, so a song on a light
    // row does not carry a black square into the light theme.
    const int s = std::max(24, side);
    QPixmap plate(s, s);
    const bool dark = isDarkTheme();
    plate.fill(dark ? QColor(0x24, 0x24, 0x26) : QColor(0xEA, 0xEA, 0xEF));
    QPainter painter(&plate);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(dark ? QColor(0xA8, 0xA8, 0xAE) : QColor(0x8E, 0x8E, 0x93));
    QFont font(QStringLiteral("Segoe UI"));
    font.setPixelSize(std::max(12, s / 3));
    painter.setFont(font);
    painter.drawText(plate.rect(), Qt::AlignCenter, QStringLiteral("♪"));
    return plate;
}

QPixmap pdfDocumentPixmap(const int side) {
    const int s = std::max(64, side);
    QPixmap plate(s, s);
    plate.fill(QColor(0x1C, 0x1C, 0x1E));
    QPainter painter(&plate);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QPixmap document = scaledIcon(":/icons/media_doc_blue.png", (s * 56) / 100);
    if (!document.isNull()) {
        painter.drawPixmap((s - document.width()) / 2, (s - document.height()) / 2, document);
    }
    painter.setPen(Qt::white);
    QFont font(QStringLiteral("Segoe UI"));
    font.setPixelSize(std::max(13, s / 18));
    font.setWeight(QFont::DemiBold);
    painter.setFont(font);
    painter.drawText(QRect(0, s / 2 - s / 16, s, s / 5), Qt::AlignCenter, QStringLiteral("PDF"));
    return plate;
}

QPixmap textDocumentPixmap(const QString& label, const int side) {
    const int s = std::max(64, side);
    QPixmap plate(s, s);
    plate.fill(QColor(0x1C, 0x1C, 0x1E));
    QPainter painter(&plate);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    const QPixmap document = scaledIcon(":/icons/media_doc_blue.png", (s * 56) / 100);
    if (!document.isNull()) {
        painter.drawPixmap((s - document.width()) / 2, (s - document.height()) / 2, document);
    }
    painter.setPen(Qt::white);
    QFont font(QStringLiteral("Segoe UI"));
    font.setPixelSize(std::max(11, s / 22));
    font.setWeight(QFont::DemiBold);
    painter.setFont(font);
    QString badge = label.toUpper();
    if (badge.size() > 5) {
        badge = badge.left(5);
    }
    painter.drawText(QRect(0, s / 2 - s / 16, s, s / 5), Qt::AlignCenter, badge);
    return plate;
}

bool bytesAt(const unsigned char* data, const std::size_t size, const std::size_t offset, const char* text) {
    const auto length = std::strlen(text);
    return offset + length <= size && std::memcmp(data + offset, text, length) == 0;
}

QString compactSize(const std::uint64_t bytes) {
    if (bytes < 1024U) {
        return QStringLiteral("%1B").arg(bytes);
    }
    const double value = static_cast<double>(bytes);
    if (bytes < 1024U * 1024U) {
        return QStringLiteral("%1KB").arg(value / 1024.0, 0, 'f', value < 10.0 * 1024.0 ? 1 : 0);
    }
    if (bytes < 1024ULL * 1024ULL * 1024ULL) {
        const double mb = value / (1024.0 * 1024.0);
        return mb >= 10.0
            ? QStringLiteral("%1MB").arg(static_cast<int>(mb + 0.5))
            : QStringLiteral("%1MB").arg(mb, 0, 'f', 1);
    }
    return QStringLiteral("%1GB").arg(value / (1024.0 * 1024.0 * 1024.0), 0, 'f', 1);
}

QColor colorForKind(const QString& label) {
    static const QColor palette[] = {
        QColor(0xC4, 0x4B, 0x4B), QColor(0x3E, 0x7C, 0xB8), QColor(0x3F, 0x8F, 0x6B),
        QColor(0xC4, 0x84, 0x2A), QColor(0x7A, 0x5A, 0xC4), QColor(0x2F, 0x8A, 0x8A),
        QColor(0xB0, 0x4E, 0x7A), QColor(0x5C, 0x6B, 0xC4), QColor(0x8A, 0x6A, 0x3B),
        QColor(0x3D, 0x7A, 0x4A), QColor(0xA1, 0x4E, 0x3C), QColor(0x4A, 0x6A, 0x8A),
    };
    return palette[qHash(label) % (sizeof(palette) / sizeof(palette[0]))];
}

QPixmap kindBadge(const QString& label, const QString& sizeText, const int side) {
    const int s = std::max(64, side);
    QPixmap plate(s, s);
    plate.fill(colorForKind(label));
    QPainter painter(&plate);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::white);
    QFont kindFont(QStringLiteral("Segoe UI"));
    kindFont.setPixelSize(std::max(16, s / 8));
    kindFont.setWeight(QFont::DemiBold);
    painter.setFont(kindFont);
    painter.drawText(QRect(8, s / 2 - s / 5, s - 16, s / 5), Qt::AlignCenter,
        QStringLiteral("[ %1 ]").arg(label));
    QFont sizeFont(QStringLiteral("Segoe UI"));
    sizeFont.setPixelSize(std::max(14, s / 10));
    painter.setFont(sizeFont);
    painter.drawText(QRect(8, s / 2 + 4, s - 16, s / 6), Qt::AlignCenter, sizeText);
    return plate;
}

// A record has no thumbnail and, in the icon grid, no caption either (the name
// lives in the tooltip). So the plate has to identify it by itself: the record's
// name is drawn on the tile, coloured per record, with the kind and size around
// it. Otherwise every record would look identical.
QPixmap recordBadge(const QString& kindLabel, const QString& name,
    const QString& sizeText, const int side) {
    const int s = std::max(64, side);
    QPixmap plate(s, s);
    plate.fill(colorForKind(name));
    QPainter painter(&plate);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::white);

    QFont smallFont(QStringLiteral("Segoe UI"));
    smallFont.setPixelSize(std::max(12, s / 12));
    painter.setFont(smallFont);
    painter.drawText(QRect(8, 6, s - 16, s / 8), Qt::AlignCenter, kindLabel);
    painter.drawText(QRect(8, s - 6 - s / 8, s - 16, s / 8), Qt::AlignCenter, sizeText);

    QFont nameFont(QStringLiteral("Segoe UI"));
    nameFont.setPixelSize(std::max(16, s / 8));
    nameFont.setWeight(QFont::DemiBold);
    painter.setFont(nameFont);
    const QFontMetrics nameMetrics(nameFont);
    const QString elided = nameMetrics.elidedText(
        name.isEmpty() ? QStringLiteral("Untitled") : name, Qt::ElideRight,
        std::max(16, s - 16));
    painter.drawText(QRect(8, s / 2 - s / 4, s - 16, s / 2),
        Qt::AlignCenter | Qt::TextWordWrap, elided);
    return plate;
}

QByteArray headBytes(const unsigned char* data, const std::size_t size) {
    // The sniffing callers pass the first bytes of an item's plaintext; clamp
    // so a hostile length can never overflow the QByteArray view.
    const auto head = static_cast<int>(std::min<std::size_t>(size, 4096U));
    return QByteArray::fromRawData(reinterpret_cast<const char*>(data), head);
}

bool looksLikeText(const unsigned char* data, std::size_t size);

FileIdentity identityFromBytes(const unsigned char* data, const std::size_t size) {
    auto named = [](const char* label, const int route) {
        FileIdentity identity;
        identity.label = QString::fromLatin1(label);
        identity.route = route;
        return identity;
    };
    if (size == 0U) {
        return named("File", 0);
    }
    // Text records carry their maker in the first bytes of the plaintext, so a
    // record is recognised by content like any other item, never by its name.
    // Route 5, not 4: a record is text, but it opens in the record editor
    // instead of the text sheet, so the two have to stay distinguishable.
    if (looksLikeRecord(headBytes(data, size))) {
        return named("Record", 5);
    }
    if (bytesAt(data, size, 0, "%PDF")) {
        return named("Pdf", 3);
    }
    if (size >= 3U && data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF) {
        return named("Jpeg", 1);
    }
    if (bytesAt(data, size, 0, "\x89PNG")) {
        return named("Png", 1);
    }
    if (bytesAt(data, size, 0, "GIF87a") || bytesAt(data, size, 0, "GIF89a")) {
        return named("Gif", 1);
    }
    if (bytesAt(data, size, 0, "BM")) {
        return named("Bmp", 1);
    }
    if (bytesAt(data, size, 0, "RIFF") && bytesAt(data, size, 8, "WEBP")) {
        return named("Webp", 1);
    }
    if (bytesAt(data, size, 0, "RIFF") && bytesAt(data, size, 8, "WAVE")) {
        return named("Wav", 2);
    }
    if (bytesAt(data, size, 0, "RIFF") && bytesAt(data, size, 8, "AVI ")) {
        return named("Avi", 1);
    }
    if (bytesAt(data, size, 0, "fLaC") || bytesAt(data, size, 0, "ID3") || bytesAt(data, size, 0, "OggS")) {
        return named(bytesAt(data, size, 0, "fLaC") ? "Flac" : (bytesAt(data, size, 0, "ID3") ? "Mp3" : "Ogg"), 2);
    }
    if (size >= 2U && data[0] == 0xFF && (data[1] == 0xFB || data[1] == 0xF3 || data[1] == 0xF2 || data[1] == 0xF1 || data[1] == 0xF9)) {
        return named(data[1] == 0xF1 || data[1] == 0xF9 ? "Aac" : "Mp3", 2);
    }
    if (size >= 12U && bytesAt(data, size, 4, "ftyp")) {
        const auto audioBrand = [](const unsigned char* brand) {
            return std::memcmp(brand, "M4A ", 4) == 0 || std::memcmp(brand, "M4B ", 4) == 0
                || std::memcmp(brand, "M4P ", 4) == 0 || std::memcmp(brand, "F4A ", 4) == 0
                || std::memcmp(brand, "F4B ", 4) == 0;
        };
        if (audioBrand(data + 8)) {
            return named("M4a", 2);
        }
        const std::size_t brandEnd = std::min(size, static_cast<std::size_t>(80));
        for (std::size_t i = 16; i + 4 <= brandEnd; i += 4) {
            if (audioBrand(data + i)) {
                return named("M4a", 2);
            }
        }
        const QString brand = QString::fromLatin1(reinterpret_cast<const char*>(data + 8), 4).trimmed();
        FileIdentity identity;
        identity.label = brand.isEmpty() ? QStringLiteral("Mp4") : brand.left(1).toUpper() + brand.mid(1).toLower();
        identity.route = 1;
        return identity;
    }
    if (size >= 4U && data[0] == 0x1A && data[1] == 0x45 && data[2] == 0xDF && data[3] == 0xA3) {
        return named("Mkv", 1);
    }
    if (bytesAt(data, size, 0, "Rar!")) {
        return named("Rar", 0);
    }
    if (size >= 4U && data[0] == 'P' && data[1] == 'K' && (data[2] == 3 || data[2] == 5 || data[2] == 7)) {
        return named("Zip", 0);
    }
    if (size >= 6U && data[0] == 0x37 && data[1] == 0x7A && data[2] == 0xBC && data[3] == 0xAF && data[4] == 0x27 && data[5] == 0x1C) {
        return named("7z", 0);
    }
    if (size >= 2U && data[0] == 0x1F && data[1] == 0x8B) {
        return named("Gz", 0);
    }
    if (bytesAt(data, size, 0, "BZh")) {
        return named("Bz2", 0);
    }
    if (size >= 6U && data[0] == 0xFD && bytesAt(data, size, 1, "7zXZ")) {
        return named("Xz", 0);
    }
    if (size >= 4U && data[0] == 0x30 && data[1] == 0x26 && data[2] == 0xB2 && data[3] == 0x75) {
        return named("Asf", 1);
    }
    if (bytesAt(data, size, 0, "FLV")) {
        return named("Flv", 1);
    }
    if (size >= 8U) {
        const char* atom = reinterpret_cast<const char*>(data + 4);
        if (std::memcmp(atom, "moov", 4) == 0 || std::memcmp(atom, "mdat", 4) == 0
            || std::memcmp(atom, "wide", 4) == 0 || std::memcmp(atom, "free", 4) == 0) {
            return named("Mov", 1);
        }
    }
    if (bytesAt(data, size, 257, "ustar")) {
        return named("Tar", 0);
    }
    if (size >= 2U && data[0] == 'M' && data[1] == 'Z') {
        return named("Exe", 0);
    }
    if (size >= 4U && data[0] == 0x7F && bytesAt(data, size, 1, "ELF")) {
        return named("Elf", 0);
    }
    if (bytesAt(data, size, 0, "SQLite format 3")) {
        return named("Sqlite", 0);
    }
    if (size >= 8U && data[0] == 0xD0 && data[1] == 0xCF && data[2] == 0x11 && data[3] == 0xE0) {
        return named("Doc", 0);
    }
    if (bytesAt(data, size, 0, "MSCF")) {
        return named("Cab", 0);
    }
    if (looksLikeText(data, size)) {
        return named("Text", 4);
    }
    return named("File", 0);
}

bool looksLikeText(const unsigned char* data, const std::size_t size) {
    if (data == nullptr || size < 4U) {
        return false;
    }
    std::size_t controls = 0U;
    for (std::size_t i = 0; i < size; ++i) {
        const unsigned char byte = data[i];
        if (byte == 0U) {
            return false;
        }
        if (byte < 32U && byte != 9U && byte != 10U && byte != 13U) {
            ++controls;
        }
    }
    return controls * 20U < size;
}

bool isTextFileName(const QString& name) {
    const QString suffix = QFileInfo(name).suffix().toLower();
    static const QStringList kText = {
        QStringLiteral("txt"), QStringLiteral("text"), QStringLiteral("log"),
        QStringLiteral("json"), QStringLiteral("jsonl"), QStringLiteral("md"),
        QStringLiteral("markdown"), QStringLiteral("csv"), QStringLiteral("tsv"),
        QStringLiteral("xml"), QStringLiteral("html"), QStringLiteral("htm"),
        QStringLiteral("css"), QStringLiteral("js"), QStringLiteral("mjs"),
        QStringLiteral("ts"), QStringLiteral("yaml"), QStringLiteral("yml"),
        QStringLiteral("ini"), QStringLiteral("cfg"), QStringLiteral("conf"),
        QStringLiteral("toml"), QStringLiteral("svg"), QStringLiteral("sh"),
        QStringLiteral("bat"), QStringLiteral("cmd"), QStringLiteral("ps1"),
        QStringLiteral("py"), QStringLiteral("srt"), QStringLiteral("vtt"),
    };
    return kText.contains(suffix);
}

QString noteFileName(QString name) {
    name = name.trimmed();
    name.replace(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|]")), QStringLiteral("_"));
    while (name.endsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char(' '))) {
        name.chop(1);
    }
    if (name.isEmpty() || name == QLatin1String("..")) {
        name = QStringLiteral("Note.txt");
    }
    if (QFileInfo(name).suffix().isEmpty()) {
        name += QStringLiteral(".txt");
    }
    return name;
}

struct LoadedText {
    QString body;
    bool truncated{false};
    QString error;
};

struct TextSaveOutcome {
    bool ok{false};
    bool already{false};
    std::int64_t id{0};
    qlonglong size{0};
    QString error;
};

FileIdentity identityFromName(const QString& name);
bool isAudioFileName(const QString& name);

FileIdentity identityForVideo(
    const std::shared_ptr<core::Vault>& vault,
    const std::int64_t video_id,
    const QString& name) {
    FileIdentity identity;
    identity.label = QStringLiteral("File");
    auto bytes = vault->read_video_range(video_id, 0U, 560U);
    if (bytes && !bytes.value().empty()) {
        identity = identityFromBytes(bytes.value().data(), bytes.value().size());
    }
    // An .m4a (and the other audio names) often carries a generic MP4 brand.
    // The extension is what puts it in the music player.
    if (isAudioFileName(name)) {
        return identityFromName(name);
    }
    // Magic wins when it recognizes the bytes. The name is only the fallback.
    if (identity.label == QStringLiteral("File")) {
        return identityFromName(name);
    }
    return identity;
}

QPair<QString, QString> songLabel(const QString& fileName) {
    const QFileInfo info(fileName);
    QString base = info.completeBaseName().trimmed();
    if (base.isEmpty()) {
        base = fileName.trimmed();
    }
    const QString original = base;
    const QRegularExpression leading(QStringLiteral("^\\s*(?:\\d{1,3}\\s*[.\\-_]\\s+)+"));
    base.remove(leading);
    base = base.trimmed();
    if (base.isEmpty()) {
        base = original;
    }
    const QStringList separators{
        QStringLiteral(" — "), QStringLiteral(" – "), QStringLiteral(" - ")};
    for (const QString& separator : separators) {
        const int at = base.indexOf(separator);
        if (at > 0 && at + separator.size() < base.size()) {
            return {base.left(at).trimmed(), base.mid(at + separator.size()).trimmed()};
        }
    }
    return {{}, base};
}

// One provider catalogue array, whichever key this provider uses for it.
QJsonArray pluginArray(const QJsonObject& catalogue, const QStringList& keys) {
    for (const QString& key : keys) {
        const QJsonArray array = catalogue.value(key).toArray();
        if (!array.isEmpty()) {
            return array;
        }
    }
    return {};
}

// "3:07" for a provider track: milliseconds when the provider says so, and
// seconds when the value is too small to be milliseconds.
QString pluginDurationText(const QJsonObject& item) {
    qint64 ms = 0;
    for (const QString& key : {QStringLiteral("durationMs"), QStringLiteral("duration_ms"),
             QStringLiteral("durationMS")}) {
        const QJsonValue value = item.value(key);
        if (value.isDouble() && value.toDouble() > 0) {
            ms = static_cast<qint64>(value.toDouble());
            break;
        }
    }
    if (ms <= 0) {
        const QJsonValue value = item.value(QStringLiteral("duration"));
        if (value.isDouble() && value.toDouble() > 0) {
            const double raw = value.toDouble();
            ms = static_cast<qint64>(raw > 36000.0 ? raw : raw * 1000.0);
        }
    }
    if (ms <= 0) {
        return {};
    }
    const qint64 seconds = ms / 1000;
    return QStringLiteral("%1:%2").arg(seconds / 60).arg(seconds % 60, 2, 10, QLatin1Char('0'));
}

// The row button's four looks: ready, busy, saved and retry. Small and quiet so
// a list of songs still reads as a list, not as a wall of buttons.
QString pluginRowButtonStyle(const QString& look, const bool dark) {
    const QString muted = dark ? QStringLiteral("#a8a8ae") : QStringLiteral("#63636a");
    const QString accent = QStringLiteral("#3390ec");
    QString border = dark ? QStringLiteral("rgba(255,255,255,64)") : QStringLiteral("rgba(0,0,0,48)");
    QString fill = dark ? QStringLiteral("rgba(255,255,255,14)") : QStringLiteral("rgba(0,0,0,8)");
    QString ink = muted;
    if (look == QLatin1String("ready") || look == QLatin1String("retry")) {
        border = accent;
        fill = dark ? QStringLiteral("rgba(51,144,236,56)") : QStringLiteral("rgba(51,144,236,34)");
        ink = dark ? QStringLiteral("#9ccbf7") : QStringLiteral("#1f6fbf");
    } else if (look == QLatin1String("saved")) {
        border = dark ? QStringLiteral("rgba(94,196,132,150)") : QStringLiteral("rgba(38,138,84,150)");
        fill = QStringLiteral("transparent");
        ink = dark ? QStringLiteral("#7fd6a2") : QStringLiteral("#1f7a4d");
    }
    return QStringLiteral(
        "QToolButton { border: 1px solid %1; border-radius: %2px; background: %3; color: %4;"
        " font-family: \"Segoe UI\"; font-size: 11px; padding: 0 6px; }"
        "QToolButton:hover { background: %5; }"
        "QToolButton:disabled { color: %4; }")
        .arg(border)
        .arg(kRowButtonHeight / 2)
        .arg(fill, ink)
        .arg(dark ? QStringLiteral("rgba(255,255,255,26)") : QStringLiteral("rgba(0,0,0,16)"));
}

bool isPdfFileName(const QString& name) {
    return QFileInfo(name).suffix().compare(QStringLiteral("pdf"), Qt::CaseInsensitive) == 0;
}

bool isAudioFileName(const QString& name) {
    const QString suffix = QFileInfo(name).suffix().toLower();
    static const QStringList kAudio = {
        QStringLiteral("mp3"), QStringLiteral("flac"), QStringLiteral("wav"),
        QStringLiteral("wave"), QStringLiteral("ogg"), QStringLiteral("oga"),
        QStringLiteral("opus"), QStringLiteral("m4a"), QStringLiteral("aac"),
        QStringLiteral("wma"), QStringLiteral("aiff"), QStringLiteral("aif"),
        QStringLiteral("alac"), QStringLiteral("mp2"), QStringLiteral("mka"),
    };
    return kAudio.contains(suffix);
}

FileIdentity identityFromName(const QString& name) {
    const QString suffix = QFileInfo(name).suffix().toLower();
    FileIdentity identity;
    if (suffix.isEmpty()) {
        identity.label = QStringLiteral("File");
        return identity;
    }
    identity.label = suffix;
    identity.label[0] = identity.label.at(0).toUpper();
    if (suffix == QLatin1String("pdf")) {
        identity.route = 3;
        return identity;
    }
    if (isTextFileName(name)) {
        identity.route = 4;
        return identity;
    }
    if (isAudioFileName(name)) {
        identity.route = 2;
        return identity;
    }
    static const QStringList kPlayable = {
        QStringLiteral("mp4"), QStringLiteral("m4v"), QStringLiteral("mkv"),
        QStringLiteral("avi"), QStringLiteral("mov"), QStringLiteral("wmv"),
        QStringLiteral("webm"), QStringLiteral("ts"), QStringLiteral("mts"),
        QStringLiteral("m2ts"), QStringLiteral("flv"), QStringLiteral("3gp"),
        QStringLiteral("mpg"), QStringLiteral("mpeg"), QStringLiteral("vob"),
        QStringLiteral("asf"), QStringLiteral("jpg"), QStringLiteral("jpeg"),
        QStringLiteral("png"), QStringLiteral("webp"), QStringLiteral("bmp"),
        QStringLiteral("gif"), QStringLiteral("heic"), QStringLiteral("heif"),
        QStringLiteral("tif"), QStringLiteral("tiff"),
    };
    identity.route = kPlayable.contains(suffix) ? 1 : 0;
    return identity;
}

bool isStillImageIdentity(const FileIdentity& identity) {
    return identity.route == 1
        && (identity.label.compare(QStringLiteral("Jpeg"), Qt::CaseInsensitive) == 0
            || identity.label.compare(QStringLiteral("Jpg"), Qt::CaseInsensitive) == 0
            || identity.label.compare(QStringLiteral("Png"), Qt::CaseInsensitive) == 0
            || identity.label.compare(QStringLiteral("Gif"), Qt::CaseInsensitive) == 0
            || identity.label.compare(QStringLiteral("Bmp"), Qt::CaseInsensitive) == 0
            || identity.label.compare(QStringLiteral("Webp"), Qt::CaseInsensitive) == 0
            || identity.label.compare(QStringLiteral("Tif"), Qt::CaseInsensitive) == 0
            || identity.label.compare(QStringLiteral("Tiff"), Qt::CaseInsensitive) == 0);
}

// Gallery items are recreated from scratch on every refreshGallery() (search
// keystrokes, tag filters, deletes...), so raw QTreeWidgetItem* /
// QListWidgetItem* captured by in-flight async watchers dangle as soon as the
// tree is cleared. Resolve items by their stored video id at completion time
// instead of keeping pointers across the async boundary.
QTreeWidgetItem* findTreeItemById(QTreeWidget* tree, const std::int64_t video_id) {
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        auto* item = tree->topLevelItem(i);
        if (item->data(0, Qt::UserRole).toLongLong() == video_id) {
            return item;
        }
    }
    return nullptr;
}

QListWidgetItem* findListItemById(QListWidget* list, const std::int64_t video_id) {
    for (int i = 0; i < list->count(); ++i) {
        auto* item = list->item(i);
        if (item->data(Qt::UserRole).toLongLong() == video_id) {
            return item;
        }
    }
    return nullptr;
}

const QPixmap& folderPixmap() {
    static const QPixmap pix(QStringLiteral(":/arke/folder-color.png"));
    return pix;
}

const QPixmap& phoneFolderPixmap() {
    static const QPixmap phone(QStringLiteral(":/arke/place-phone.png"));
    return phone;
}

void updateIconItemText(QListWidgetItem* item);

QString vaultErrorText(const core::VaultError& error) {
    if (!error.technical_detail.empty()) {
        return QString::fromStdString(error.technical_detail);
    }
    return QString::fromUtf8(core::user_message(error.code).data());
}

qlonglong pixelCount(const std::uint32_t width, const std::uint32_t height) {
    const auto product =
        static_cast<unsigned long long>(width) * static_cast<unsigned long long>(height);
    constexpr auto limit = static_cast<unsigned long long>(std::numeric_limits<qlonglong>::max());
    if (product > limit) {
        return std::numeric_limits<qlonglong>::max();
    }
    return static_cast<qlonglong>(product);
}

void addLibraryEntry(
    QListWidget* list,
    QTreeWidget* tree,
    const qlonglong role_id,
    const int kind,
    const QString& name,
    const QString& meta,
    const QPixmap& pixmap = folderPixmap(),
    const QString& networkId = {}, const QString& remotePath = {}) {
    auto* iconItem = new QListWidgetItem(list);
    iconItem->setData(Qt::UserRole, role_id);
    if (!remotePath.isEmpty()) iconItem->setData(kRemotePathRole, remotePath);
    if (!networkId.isEmpty()) iconItem->setData(kNetworkIdRole, networkId);
    iconItem->setData(Qt::UserRole + 1, name);
    iconItem->setData(Qt::UserRole + 3, name);
    iconItem->setData(Qt::UserRole + 5, meta);
    iconItem->setData(Qt::UserRole + 12, kind);
    iconItem->setData(Qt::UserRole + 4, pixmap);
    iconItem->setIcon(QIcon(pixmap));
    iconItem->setToolTip(name);
    updateIconItemText(iconItem);

    auto* treeItem = new QTreeWidgetItem(tree);
    treeItem->setText(0, name);
    treeItem->setText(1, meta);
    treeItem->setIcon(0, QIcon(pixmap));
    treeItem->setData(0, Qt::UserRole, role_id);
    if (!remotePath.isEmpty()) treeItem->setData(0, kRemotePathRole, remotePath);
    if (!networkId.isEmpty()) {
        treeItem->setData(0, kNetworkIdRole, networkId);
        treeItem->setToolTip(1, meta);
    }
    treeItem->setData(0, Qt::UserRole + 12, kind);
    treeItem->setToolTip(0, name);
}

// Icon/list cards show the video name plus, in large-icon (IconMode) view, the
// tags underneath so tag-based searches are visible at a glance. The compact
// List mode keeps the single-line name. The display text is derived from data
// roles so it can be rebuilt when the user switches view modes.
void updateIconItemText(QListWidgetItem* item) {
    const QString name = item->data(Qt::UserRole + 1).toString();
    // Icon mode is a picture grid. The name stays in the tooltip, not under the tile.
    if (item->listWidget() != nullptr
        && item->listWidget()->viewMode() == QListView::IconMode) {
        item->setText(QString());
        return;
    }
    item->setText(name);
}

void layoutInstagramGrid(QListWidget* list) {
    if (list == nullptr || list->viewMode() != QListView::IconMode) {
        return;
    }
    // Qt can reserve room for a scroll bar while wrapping items, before
    // the viewport actually shrinks. Sizing from the live viewport then
    // makes the last column wrap and unwrap on every scroll bar change.
    const int gutter = list->verticalScrollBarPolicy() == Qt::ScrollBarAsNeeded
        ? list->verticalScrollBar()->sizeHint().width() : 0;
    const int width = std::max(1, list->maximumViewportSize().width() - gutter);
    const int tileTarget = QSettings().value(QStringLiteral("gallery/tileSize"), 0).toInt();
    int cell = 0;
    if (tileTarget > 0) {
        const int target = std::clamp(tileTarget, 96, 360);
        const int columns = std::max(2, (width + target / 2) / target);
        cell = std::max(56, (width - 1) / columns);
    } else {
        const bool explorer = list->property("explorerLayout").toBool();
        const int columns = explorer ? std::max(2, (width + 80) / 180) : std::max(5, width / 124);
        // Qt reserves an extra edge pixel when wrapping icon cells at exact multiples.
        cell = std::max(72, (width - 1) / columns);
    }
    if (list->gridSize() == QSize(cell, cell)) {
        return;
    }
    list->setGridSize(QSize(cell, cell));
    list->setIconSize(QSize(cell, cell));
}

// Square cover tiles, a hairline gap, and a small duration on the picture.
class InstagramDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
        const QModelIndex& index) const override {
        const auto* view = qobject_cast<const QListView*>(option.widget);
        if (view != nullptr && view->viewMode() == QListView::ListMode) {
            painter->save();
            painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
            if (index.data(kCutDimRole).toBool()) {
                painter->setOpacity(0.45);
            }
            const QRect row = option.rect;
            const bool selected = option.state.testFlag(QStyle::State_Selected);
            const bool hovered = option.state.testFlag(QStyle::State_MouseOver);
            if (selected) {
                painter->fillRect(row, QColor(38, 114, 200, 70));
            } else if (hovered) {
                painter->fillRect(row, isDarkTheme() ? QColor(255, 255, 255, 16) : QColor(0, 0, 0, 12));
            }
            const QRect thumb(row.left() + 14, row.top() + (row.height() - 44) / 2, 44, 44);
            painter->fillRect(thumb, isDarkTheme() ? QColor(28, 28, 30) : option.palette.color(QPalette::AlternateBase));
            const QPixmap source = index.data(Qt::UserRole + 4).value<QPixmap>();
            const int rowKind = index.data(Qt::UserRole + 12).toInt();
            const bool folderRow = rowKind == 1 || rowKind == 2 || isSharedLibrary(rowKind);
            const bool kindTile = !index.data(Qt::UserRole + 15).toString().isEmpty()
                && index.data(Qt::UserRole + 16).toInt() == 0;
            if (!source.isNull()) {
                if (folderRow || kindTile) {
                    const QPixmap scaled = source.scaled(
                        thumb.size(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
                    painter->drawPixmap(
                        thumb.x() + (thumb.width() - scaled.width()) / 2,
                        thumb.y() + (thumb.height() - scaled.height()) / 2,
                        scaled);
                } else {
                    const QPixmap scaled = source.scaled(
                        thumb.size(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
                    const int cropX = std::max(0, (scaled.width() - thumb.width()) / 2);
                    const int cropY = std::max(0, (scaled.height() - thumb.height()) / 2);
                    painter->drawPixmap(thumb, scaled, QRect(cropX, cropY, thumb.width(), thumb.height()));
                }
            } else if (isPdfFileName(index.data(Qt::UserRole + 1).toString())) {
                painter->setPen(QColor(142, 142, 147));
                QFont badge(QStringLiteral("Segoe UI"));
                badge.setPixelSize(11);
                badge.setWeight(QFont::DemiBold);
                painter->setFont(badge);
                painter->drawText(thumb, Qt::AlignCenter, QStringLiteral("PDF"));
            }
            const int textLeft = thumb.right() + 12;
            const QString name = index.data(Qt::UserRole + 1).toString();
            const QString sizeText = index.data(Qt::UserRole + 5).toString();
            const QString tags = index.data(Qt::UserRole + 2).toString();
            // A provider track is the library's normal music row: the title on
            // top and the artist · duration line under it. The row's Download
            // button is a widget pinned over the right edge, so the text stops
            // short of it instead of running underneath.
            if (index.data(kRowStateRole).toInt() != 0) {
                const QString subtitle = index.data(kRowSubtitleRole).toString();
                const int textWidth =
                    std::max(24, row.right() - 16 - kRowButtonReserve - textLeft);
                QFont titleFont(QStringLiteral("Segoe UI"));
                titleFont.setPointSize(10);
                const QFontMetrics titleMetrics(titleFont);
                painter->setFont(titleFont);
                painter->setPen(option.palette.color(QPalette::Text));
                painter->drawText(QRect(textLeft, row.top() + 12, textWidth, 18),
                    Qt::AlignLeft | Qt::AlignVCenter,
                    titleMetrics.elidedText(name, Qt::ElideRight, textWidth));
                if (!subtitle.isEmpty()) {
                    QFont detailFont(QStringLiteral("Segoe UI"));
                    detailFont.setPointSize(9);
                    const QFontMetrics detailMetrics(detailFont);
                    painter->setFont(detailFont);
                    painter->setPen(isDarkTheme() ? QColor(168, 168, 174) : QColor(99, 99, 104));
                    painter->drawText(QRect(textLeft, row.top() + 31, textWidth, 16),
                        Qt::AlignLeft | Qt::AlignVCenter,
                        detailMetrics.elidedText(subtitle, Qt::ElideRight, textWidth));
                }
                painter->setPen(isDarkTheme() ? QColor(255, 255, 255, 16) : QColor(0, 0, 0, 20));
                painter->drawLine(row.left() + 14, row.bottom(), row.right() - 14, row.bottom());
                painter->restore();
                return;
            }
            // One line per row: icon, name, then the meta pinned right. Folders
            // carry no meta at all - the stacked "Folder" caption is what made
            // list rows look like a broken table.
            const QString meta = folderRow
                ? (index.data(kShareUsageRole).isValid() ? sizeText : tags)
                : (tags.isEmpty() ? sizeText : QStringLiteral("%1  ·  %2").arg(sizeText, tags));
            QFont nameFont(QStringLiteral("Segoe UI"));
            nameFont.setPointSize(10);
            QFont metaFont(QStringLiteral("Segoe UI"));
            metaFont.setPointSize(9);
            const QFontMetrics nameMetrics(nameFont);
            const QFontMetrics metaMetrics(metaFont);
            const int metaWidth = meta.isEmpty()
                ? 0
                : std::min(metaMetrics.horizontalAdvance(meta) + 12, row.width() / 2);
            const int nameRight = std::max(textLeft + 24, row.right() - 16 - metaWidth);
            painter->setFont(nameFont);
            painter->setPen(option.palette.color(QPalette::Text));
            painter->drawText(QRect(textLeft, row.top(), nameRight - textLeft, row.height()),
                Qt::AlignLeft | Qt::AlignVCenter,
                nameMetrics.elidedText(name, Qt::ElideRight, nameRight - textLeft));
            if (!meta.isEmpty()) {
                painter->setFont(metaFont);
                painter->setPen(isDarkTheme() ? QColor(168, 168, 174) : QColor(99, 99, 104));
                painter->drawText(QRect(nameRight, row.top(), metaWidth, row.height()),
                    Qt::AlignRight | Qt::AlignVCenter,
                    metaMetrics.elidedText(meta, Qt::ElideLeft, metaWidth));
            }
            painter->setPen(isDarkTheme() ? QColor(255, 255, 255, 16) : QColor(0, 0, 0, 20));
            painter->drawLine(row.left() + 14, row.bottom(), row.right() - 14, row.bottom());
            painter->restore();
            return;
        }
        if (view == nullptr || view->viewMode() != QListView::IconMode) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }
        painter->save();
        painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
        if (index.data(kCutDimRole).toBool()) {
            painter->setOpacity(0.45);
        }
        const QRect tile = option.rect.adjusted(1, 1, -1, -1);
        painter->setRenderHint(QPainter::Antialiasing);
        QPainterPath outline;
        outline.addRoundedRect(tile, 5, 5);
        painter->setClipPath(outline, Qt::IntersectClip);
        const bool sidebar = view->property("explorerLayout").toBool();
        const QPixmap source = index.data(Qt::UserRole + 4).value<QPixmap>();
        const int tileKind = index.data(Qt::UserRole + 12).toInt();
        const bool folderTile = tileKind == 1 || tileKind == 2 || isSharedLibrary(tileKind);
        if (tileKind == kKindNetwork && index.data(kShareUsageRole).isValid()) {
            const bool selected = option.state.testFlag(QStyle::State_Selected);
            const auto ink = option.palette.color(QPalette::Text);
            QColor border = ink;
            border.setAlpha(38);
            auto bg = selected ? option.palette.color(QPalette::Highlight) : ink;
            bg.setAlpha(selected ? 55 : option.state.testFlag(QStyle::State_MouseOver) ? 21 : 8);
            painter->setPen(QPen(selected ? option.palette.color(QPalette::Highlight) : border));
            painter->setBrush(bg);
            painter->drawRoundedRect(tile.adjusted(1,1,-1,-1), 8, 8);
            const bool wide = tile.width() >= 220 && tile.height() < 116;
            const auto extent = wide ? 36 : qBound(16, tile.height() - 66, 64);
            const int left = tile.left() + (wide ? extent + 20 : 10);
            const int width = tile.right() - left - 9;
            const int top = wide ? tile.center().y() - 25 : tile.center().y() + (extent - 50) / 2;
            painter->drawPixmap(QRect(wide ? tile.left() + 10 : tile.center().x() - extent / 2,
                wide ? tile.center().y() - extent / 2 : top - extent - 4, extent, extent), source);
            auto font = option.font;
            font.setPixelSize(13);
            font.setWeight(QFont::DemiBold);
            painter->setFont(font);
            painter->setPen(ink);
            const auto align = (wide ? Qt::AlignLeft : Qt::AlignHCenter) | Qt::AlignVCenter;
            painter->drawText(QRect(left, top, width, 18), align, painter->fontMetrics().elidedText(
                index.data(Qt::UserRole + 1).toString(), Qt::ElideMiddle, width));
            const double used = index.data(kShareUsageRole).toDouble();
            painter->setPen(Qt::NoPen);
            painter->setBrush(border);
            painter->drawRoundedRect(QRectF(left, top + 22, width, 6), 3, 3);
            painter->setBrush(used > .9 ? QColor("#ed5656") : option.palette.color(QPalette::Highlight));
            painter->drawRoundedRect(QRectF(left, top + 22, width * used, 6), 3, 3);
            font.setWeight(QFont::Normal);
            font.setPixelSize(12);
            painter->setFont(font);
            auto subtle = ink;
            subtle.setAlpha(180);
            painter->setPen(subtle);
            painter->drawText(QRect(left, top + 32, width, 18), align, painter->fontMetrics().elidedText(
                index.data(Qt::UserRole + 5).toString(), Qt::ElideRight, width));
            painter->restore();
            return;
        }
        if (folderTile && sidebar) {
            const bool selected = option.state.testFlag(QStyle::State_Selected);
            const bool hovered = option.state.testFlag(QStyle::State_MouseOver);
            if (selected || hovered) {
                QColor shade = option.palette.color(selected ? QPalette::Highlight : QPalette::Text);
                shade.setAlpha(selected ? 62 : 14);
                painter->fillPath(outline, shade);
            }
            const auto title = index.data(Qt::UserRole + 1).toString();
            QFont label(QStringLiteral("Segoe UI"));
            label.setPixelSize(13);
            painter->setFont(label);
            const QFontMetrics metrics(label);
            const int extent = std::min({124, tile.width() * 2 / 3, tile.height() - metrics.height() - 10});
            const int y = tile.top() + (tile.height() - extent - metrics.height() - 5) / 2;
            painter->drawPixmap(QRect(tile.center().x() - extent / 2, y, extent, extent), source);
            painter->setPen(option.palette.color(QPalette::Text));
            painter->drawText(QRect(tile.x() + 6, y + extent + 5, tile.width() - 12, metrics.height()),
                Qt::AlignCenter, metrics.elidedText(title, Qt::ElideMiddle, tile.width() - 12));
            if (option.state.testFlag(QStyle::State_HasFocus)) {
                painter->setBrush(Qt::NoBrush);
                painter->setPen(QPen(option.palette.color(QPalette::Highlight), 1.5));
                painter->drawRoundedRect(tile.adjusted(1,1,-1,-1), 5, 5);
            }
            painter->restore();
            return;
        }
        painter->fillRect(tile, isDarkTheme() ? QColor(22, 22, 24) : option.palette.color(QPalette::AlternateBase));
        const bool kindTile = !index.data(Qt::UserRole + 15).toString().isEmpty()
            && index.data(Qt::UserRole + 16).toInt() == 0;
        if (!source.isNull()) {
            if (folderTile) {
                const int pad = std::max(10, tile.width() / 7);
                const QRect box = tile.adjusted(pad, pad, -pad, -pad);
                const QPixmap scaled = source.scaled(
                    box.size(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
                painter->drawPixmap(
                    box.x() + (box.width() - scaled.width()) / 2,
                    box.y() + (box.height() - scaled.height()) / 2,
                    scaled);
            } else if (kindTile) {
                const QPixmap scaled = source.scaled(
                    tile.size(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
                painter->drawPixmap(
                    tile.x() + (tile.width() - scaled.width()) / 2,
                    tile.y() + (tile.height() - scaled.height()) / 2,
                    scaled);
            } else {
                const QPixmap scaled = source.scaled(
                    tile.size(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
                const int cropX = std::max(0, (scaled.width() - tile.width()) / 2);
                const int cropY = std::max(0, (scaled.height() - tile.height()) / 2);
                painter->drawPixmap(
                    tile, scaled, QRect(cropX, cropY, tile.width(), tile.height()));
            }
        } else if (isPdfFileName(index.data(Qt::UserRole + 1).toString())) {
            painter->setPen(QColor(174, 174, 178));
            QFont badge(QStringLiteral("Segoe UI"));
            badge.setPixelSize(std::max(12, tile.height() / 8));
            badge.setWeight(QFont::DemiBold);
            painter->setFont(badge);
            painter->drawText(tile, Qt::AlignCenter, QStringLiteral("PDF"));
        }
        const bool selected = option.state.testFlag(QStyle::State_Selected);
        const bool hovered = option.state.testFlag(QStyle::State_MouseOver);
        if (hovered && !selected) {
            painter->fillRect(tile, QColor(255, 255, 255, 28));
        }
        if (selected) {
            painter->fillRect(tile, QColor(0, 0, 0, 70));
            painter->setPen(QPen(option.palette.color(QPalette::Highlight), 3));
            painter->setBrush(Qt::NoBrush);
            painter->drawRoundedRect(QRectF(tile).adjusted(1.5, 1.5, -1.5, -1.5), 4, 4);
        }
        if (folderTile) {
            const QString name = index.data(Qt::UserRole + 1).toString();
            const QRect shade(tile.left(), tile.bottom() - 36, tile.width(), 36);
            QLinearGradient fade(shade.topLeft(), shade.bottomLeft());
            fade.setColorAt(0.0, QColor(0, 0, 0, 0));
            fade.setColorAt(1.0, QColor(0, 0, 0, 190));
            painter->fillRect(shade, fade);
            QFont titleFont(QStringLiteral("Segoe UI"));
            titleFont.setPixelSize(12);
            titleFont.setWeight(QFont::DemiBold);
            painter->setFont(titleFont);
            painter->setPen(Qt::white);
            const QFontMetrics titleMetrics(titleFont);
            painter->drawText(
                QRect(tile.left() + 6, tile.bottom() - titleMetrics.height() - 6, tile.width() - 12, titleMetrics.height()),
                Qt::AlignLeft | Qt::AlignVCenter,
                titleMetrics.elidedText(name, Qt::ElideRight, tile.width() - 12));
            painter->restore();
            return;
        }
        if (kindTile) {
            painter->restore();
            return;
        }
        const QString fileName = index.data(Qt::UserRole + 1).toString();
        const int route = index.data(Qt::UserRole + 16).toInt();
        const bool knownAudio = !index.data(Qt::UserRole + 15).toString().isEmpty() && route == 2;
        if (knownAudio || (!index.data(Qt::UserRole + 15).isValid() && isAudioFileName(fileName))) {
            QString artist = index.data(Qt::UserRole + 13).toString();
            QString title = index.data(Qt::UserRole + 14).toString();
            if (title.isEmpty()) {
                const auto parsed = songLabel(fileName);
                artist = parsed.first;
                title = parsed.second;
            }
            const QRect shade(tile.left(), tile.bottom() - 46, tile.width(), 46);
            QLinearGradient fade(shade.topLeft(), shade.bottomLeft());
            fade.setColorAt(0.0, QColor(0, 0, 0, 0));
            fade.setColorAt(1.0, QColor(0, 0, 0, 190));
            painter->fillRect(shade, fade);
            const QRect text = tile.adjusted(6, 0, -6, -5);
            QFont titleFont(QStringLiteral("Segoe UI"));
            titleFont.setPixelSize(12);
            titleFont.setWeight(QFont::DemiBold);
            painter->setFont(titleFont);
            const QFontMetrics titleMetrics(titleFont);
            painter->setPen(Qt::white);
            painter->drawText(
                QRect(text.left(), text.bottom() - (artist.isEmpty() ? titleMetrics.height() : titleMetrics.height() + 14),
                    text.width(), titleMetrics.height()),
                Qt::AlignLeft | Qt::AlignVCenter,
                titleMetrics.elidedText(title, Qt::ElideRight, text.width()));
            if (!artist.isEmpty()) {
                QFont artistFont(QStringLiteral("Segoe UI"));
                artistFont.setPixelSize(11);
                painter->setFont(artistFont);
                painter->setPen(QColor(220, 220, 224));
                const QFontMetrics artistMetrics(artistFont);
                painter->drawText(
                    QRect(text.left(), text.bottom() - artistMetrics.height(), text.width(), artistMetrics.height()),
                    Qt::AlignLeft | Qt::AlignVCenter,
                    artistMetrics.elidedText(artist, Qt::ElideRight, text.width()));
            }
            painter->restore();
            return;
        }
        const bool pdfFile = route == 3 || isPdfFileName(fileName);
        const bool textFile = route == 4 || isTextFileName(fileName);
        if (pdfFile || textFile) {
            QString title = fileName;
            if (pdfFile) {
                const int dot = title.lastIndexOf(QLatin1Char('.'));
                if (dot > 0) {
                    title = title.left(dot);
                }
            }
            const QRect shade(tile.left(), tile.bottom() - 36, tile.width(), 36);
            QLinearGradient fade(shade.topLeft(), shade.bottomLeft());
            fade.setColorAt(0.0, QColor(0, 0, 0, 0));
            fade.setColorAt(1.0, QColor(0, 0, 0, 190));
            painter->fillRect(shade, fade);
            QFont titleFont(QStringLiteral("Segoe UI"));
            titleFont.setPixelSize(12);
            titleFont.setWeight(QFont::DemiBold);
            painter->setFont(titleFont);
            painter->setPen(Qt::white);
            const QFontMetrics titleMetrics(titleFont);
            painter->drawText(
                QRect(tile.left() + 6, tile.bottom() - titleMetrics.height() - 6, tile.width() - 12, titleMetrics.height()),
                Qt::AlignLeft | Qt::AlignVCenter,
                titleMetrics.elidedText(title, Qt::ElideRight, tile.width() - 12));
            painter->restore();
            return;
        }
        const QString duration = index.data(Qt::UserRole + 3).toString();
        if (!duration.isEmpty()) {
            QFont font = painter->font();
            font.setPixelSize(12);
            font.setWeight(QFont::DemiBold);
            painter->setFont(font);
            const QRect text = tile.adjusted(8, 0, -8, -6);
            painter->setPen(QColor(0, 0, 0, 180));
            painter->drawText(text.translated(0, 1), Qt::AlignLeft | Qt::AlignBottom, duration);
            painter->setPen(Qt::white);
            painter->drawText(text, Qt::AlignLeft | Qt::AlignBottom, duration);
        }
        painter->restore();
    }

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        const auto* view = qobject_cast<const QListView*>(option.widget);
        if (view != nullptr && view->viewMode() == QListView::ListMode) {
            return QSize(std::max(1, option.rect.width()), 62);
        }
        if (view != nullptr && view->viewMode() == QListView::IconMode
            && view->gridSize().isValid()) {
            return view->gridSize();
        }
        return QStyledItemDelegate::sizeHint(option, index);
    }
};

class IconGrid final : public QListWidget {
public:
    using QListWidget::QListWidget;

    // Called as a drag starts from this view, so the gallery can record the
    // rows being dragged before any drop target is known.
    std::function<void()> onDragStart;
    // Ctrl + wheel over the picture grid steps the tile size preference.
    std::function<void(int)> onTileZoom;

    void setChromeInset(const int top, const int bottom) {
        if (chromeTop_ == top && chromeBottom_ == bottom) {
            return;
        }
        chromeTop_ = top;
        chromeBottom_ = bottom;
        setViewportMargins(0, top, 0, bottom);
    }

protected:
    void startDrag(Qt::DropActions actions) override {
        if (onDragStart) {
            onDragStart();
        }
        QListWidget::startDrag(actions);
    }

    void resizeEvent(QResizeEvent* event) override {
        QListWidget::resizeEvent(event);
        layoutInstagramGrid(this);
    }
    void wheelEvent(QWheelEvent* event) override {
        if (viewMode() == QListView::IconMode && event->modifiers().testFlag(Qt::ControlModifier)
            && onTileZoom && event->angleDelta().y() != 0) {
            onTileZoom(event->angleDelta().y() > 0 ? 1 : -1);
            event->accept();
            return;
        }
        QListWidget::wheelEvent(event);
    }

private:
    int chromeTop_{-1};
    int chromeBottom_{-1};
};

// The details tree needs the same drag-start hook as IconGrid. Qt hands the
// drop target only mime data, so the rows are recorded by the source view.
class GalleryTree final : public QTreeWidget {
public:
    using QTreeWidget::QTreeWidget;

    std::function<void()> onDragStart;

protected:
    void startDrag(Qt::DropActions actions) override {
        if (onDragStart) {
            onDragStart();
        }
        QTreeWidget::startDrag(actions);
    }
};

// Sidebar folder drags carry just the vault folder id, so the tab strip can
// open that folder in a new tab without a model pointer.
constexpr char kFolderDragMime[] = "application/x-mvpvault-folder-id";

class FolderTreeWidget final : public QTreeWidget {
public:
    using QTreeWidget::QTreeWidget;

protected:
    void startDrag(Qt::DropActions) override {
        auto* item = currentItem();
        if (item == nullptr) {
            return;
        }
        auto* mime = new QMimeData();
        mime->setData(QString::fromLatin1(kFolderDragMime),
            QByteArray::number(item->data(0, Qt::UserRole).toLongLong()));
        QDrag drag(this);
        drag.setMimeData(mime);
        drag.exec(Qt::CopyAction);
    }
};

enum class CaptionGlyph { Minimize, Maximize, Restore, Close };

class CaptionButton final : public QAbstractButton {
public:
    explicit CaptionButton(const CaptionGlyph glyph, QWidget* parent = nullptr)
        : QAbstractButton(parent), glyph_(glyph) {
        setFixedSize(34, 44);
        setGlyph(glyph);
        setCursor(Qt::ArrowCursor);
        setFocusPolicy(Qt::NoFocus);
    }

    void setGlyph(const CaptionGlyph glyph) {
        glyph_ = glyph;
        const QString label = glyph == CaptionGlyph::Close ? tr("Close")
            : glyph == CaptionGlyph::Minimize ? tr("Minimize")
            : glyph == CaptionGlyph::Maximize ? tr("Maximize") : tr("Restore");
        setAccessibleName(label);
        setToolTip(label);
        update();
    }

protected:
    void enterEvent(QEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }

    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        const bool close = glyph_ == CaptionGlyph::Close;
        painter.setRenderHint(QPainter::Antialiasing);
        if (underMouse()) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(close ? QColor(212, 46, 56) : QColor(138, 139, 148, isDown() ? 70 : 42));
            painter.drawRoundedRect(rect().adjusted(1, 6, -1, -6), 6, 6);
        }
        QColor ink = palette().color(QPalette::WindowText);
        ink.setAlpha(underMouse() ? 255 : 195);
        const auto icon = glyph_ == CaptionGlyph::Minimize ? QStringLiteral("arke/win-min")
            : glyph_ == CaptionGlyph::Maximize ? QStringLiteral("arke/win-max")
            : glyph_ == CaptionGlyph::Restore ? QStringLiteral("arke/win-restore")
            : QStringLiteral("arke/win-close");
        icons::lucideSolid(icon, close && underMouse() ? QColor(Qt::white) : ink)
            .paint(&painter, QRect((width() - 16) / 2, (height() - 16) / 2, 16, 16));
    }

private:
    CaptionGlyph glyph_;
};

// Paint behind the scroll area so the artwork stays still on short screens.
// The first-run and unlock screens share a title, a path field and a
// centered form. Keep the backdrop independent of the unlocked gallery.
class VaultEntryPage final : public QWidget {
public:
    using QWidget::QWidget;
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter paint(this);
        const bool dark = palette().color(QPalette::Window).lightness() < 128;
        paint.fillRect(rect(), dark ? QColor(25, 25, 28) : QColor(241, 242, 245));
        const int tint = 255 - glassVeilAlpha(dark);
        auto glow = [&](QPoint center, QColor color, int alpha) {
            QRadialGradient light(center, std::max(width(),height()) * 0.86);
            color.setAlpha(tint * alpha / 255);
            light.setColorAt(0, color);
            color.setAlpha(0);
            light.setColorAt(1, color);
            paint.fillRect(rect(), light);
        };
        glow(QPoint(width() / 4, -20), QColor(221, 130, 54), 84);
        glow(QPoint(width(), height()), palette().color(QPalette::Highlight), 128);
        glow(QPoint(0, height()), QColor(120, 94, 183), 75);
    }
};

QLabel* heading(const QString& text, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    label->setObjectName(QStringLiteral("pageTitle"));
    // A wrapped title is what lets the auth card shrink with the window instead
    // of forcing a card (and a window) wider than a small screen.
    label->setWordWrap(true);
    return label;
}

QLabel* description(const QString& text, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    label->setObjectName(QStringLiteral("description"));
    label->setWordWrap(true);
    return label;
}
void addEntryHeader(QVBoxLayout* layout, const QString& title, const QString& hint) {
    auto* card = layout->parentWidget();
    layout->setContentsMargins(28, 24, 28, 24);
    layout->setSpacing(9);
    auto* brand = new QHBoxLayout;
    brand->setSpacing(8);
    auto* folder = new QLabel(card);
    folder->setPixmap(QIcon(QStringLiteral(":/arke/folder-color.png")).pixmap(24,24));
    brand->addWidget(folder);
    auto* name = new QLabel(QStringLiteral("Mega Vault Protect"), card);
    name->setObjectName(QStringLiteral("vaultBrand"));
    brand->addWidget(name, 1);
    auto* appearance = new QComboBox(card);
    appearance->setObjectName(QStringLiteral("entryTheme"));
    appearance->setAccessibleName(QObject::tr("Appearance"));
    appearance->setToolTip(QObject::tr("Change the app theme"));
    appearance->addItem(icons::lucide(QStringLiteral("arke/window")), QObject::tr("System"), int(ThemeMode::System));
    appearance->addItem(icons::lucide(QStringLiteral("arke/sun")), QObject::tr("Light"), int(ThemeMode::Light));
    appearance->addItem(icons::lucide(QStringLiteral("arke/theme")), QObject::tr("Dark"), int(ThemeMode::Dark));
    appearance->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    auto syncChoice = [appearance] {
        const QSignalBlocker block(appearance);
        appearance->setCurrentIndex(appearance->findData(int(savedThemeMode())));
    };
    syncChoice();
    QObject::connect(appearance, qOverload<int>(&QComboBox::activated), appearance, [appearance](int index) {
        const ThemeMode mode = ThemeMode(appearance->itemData(index).toInt());
        setThemeMode(mode);
    });
    QObject::connect(qApp, &QApplication::paletteChanged, appearance, [appearance,syncChoice] {
        QTimer::singleShot(0, appearance, syncChoice);
    });
    brand->addWidget(appearance);
    layout->addLayout(brand);
    layout->addWidget(heading(title, card));
    layout->addWidget(description(hint, card));
}

void addFieldLabel(QVBoxLayout* layout, QWidget* field, const QString& text) {
    auto* label = new QLabel(text, layout->parentWidget());
    if (auto* password = qobject_cast<QLineEdit*>(field)) {
        if (password->echoMode() == QLineEdit::Password) {
            auto* reveal = password->addAction(icons::lucide(QStringLiteral("eye")), QLineEdit::TrailingPosition);
            reveal->setVisible(!password->text().isEmpty());
            reveal->setText(QStringLiteral("Show password"));
            reveal->setToolTip(reveal->text());
            QObject::connect(reveal, &QAction::triggered, password, [password, reveal] {
                const bool hidden = password->echoMode() == QLineEdit::Password;
                password->setEchoMode(hidden ? QLineEdit::Normal : QLineEdit::Password);
                reveal->setText(hidden ? QStringLiteral("Hide password") : QStringLiteral("Show password"));
                reveal->setToolTip(reveal->text());
                reveal->setIcon(icons::lucide(hidden ? QStringLiteral("eye-off") : QStringLiteral("eye")));
            });
            QObject::connect(password, &QLineEdit::textChanged, password, [password, reveal](const QString& value) {
                if (value.isEmpty()) {
                    password->setEchoMode(QLineEdit::Password);
                    reveal->setText(QStringLiteral("Show password"));
                    reveal->setToolTip(reveal->text());
                    reveal->setIcon(icons::lucide(QStringLiteral("eye")));
                }
                reveal->setVisible(!value.isEmpty());
            });
        }
    }
    label->setObjectName(QStringLiteral("fieldLabel"));
    label->setBuddy(field);
    field->setAccessibleName(text);
    auto* entry = qobject_cast<QLineEdit*>(field);
    if (entry && entry->echoMode() == QLineEdit::Password) {
        auto* row = new QHBoxLayout;
        row->addWidget(label);
        row->addStretch();
        addCapsLockHint(entry, row);
        layout->addLayout(row);
    } else {
        layout->addWidget(label);
    }
}

// Height a labelled control needs once the stylesheet's border, padding and the
// platform font are accounted for. The literal 38 this replaces was measured on
// one font: at larger text sizes the glyphs, the caret and the bottom border no
// longer fit, which read as "the path field and Browse are cut off".
int authControlHeight(const QFontMetrics& metrics) {
    return std::max(38, metrics.height() + 20);
}

// The storage-path row: text field plus its Browse action. Both keep the same
// height, the row keeps that height as a floor, and vertical policies are Fixed
// so a window dragged short makes the card scroll rather than shave the row.
void configureAuthRow(QWidget* row, QLineEdit* field, QPushButton* browse) {
    if (row == nullptr || field == nullptr || browse == nullptr) {
        return;
    }
    // Show the root of a remembered path without moving the caret during edits.
    QObject::connect(field, &QLineEdit::textChanged, field, [field](const QString& path) {
        field->setToolTip(path);
        if (!field->isModified()) field->setCursorPosition(0);
    });
    const int height = authControlHeight(field->fontMetrics());
    field->setMinimumHeight(height);
    field->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    browse->setMinimumHeight(height);
    browse->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    row->setMinimumHeight(height);
    row->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

QLabel* errorLabel(QWidget* parent) {
    auto* label = new QLabel(parent);
    label->setObjectName(QStringLiteral("errorLabel"));
    label->setWordWrap(true);
    label->hide();
    return label;
}

QFrame* cardFor(QWidget* page) {
    auto* card = new QFrame(page);
    card->setObjectName(QStringLiteral("card"));
    card->setMaximumWidth(514);
    card->setStyleSheet(QStringLiteral(R"(
        QFrame#card { background: palette(button); border: 1px solid rgba(135,135,145,54); border-radius: 12px; }
        QLabel#pageTitle { font: 600 23px "Segoe UI"; color: palette(text); }
        QLabel#vaultBrand { color: palette(text); font: 600 13px "Segoe UI"; }
        QLabel#description { color: palette(text); font-size: 13px; }
        QLabel#fieldLabel { color: palette(text); font: 600 13px "Segoe UI"; padding-top: 3px; }
        QLineEdit, QComboBox { background: rgba(135,135,145,19); color: palette(text);
            border: 1px solid rgba(135,135,145,52); border-radius: 6px; padding-left: 9px; }
        QLineEdit:focus, QComboBox:focus { border-color: palette(highlight); }
        QPushButton { border-radius: 6px; font: 13px "Segoe UI"; }
        QComboBox#entryTheme { background: rgba(136,136,148,17); padding-left: 6px; font-size: 12px;
            min-height: 27px; border: 1px solid transparent; }
        QComboBox#entryTheme:hover { background: rgba(136,136,148,30); }
        QComboBox#entryTheme:focus { border-color:palette(highlight); }
        QPushButton:focus { border-color: palette(highlight); }
        QPushButton[primary="true"]:focus { border-color: palette(highlighted-text); }
        QPushButton[primary="true"] { color: palette(highlighted-text); font-weight: 600; background: palette(highlight); }
        QPushButton[quiet="true"] { color: palette(text); background: transparent; }
        QPushButton[quiet="true"]:hover { background: rgba(140,140,150,28); }
        QPushButton[primary="true"]:disabled { background: palette(mid); color: palette(button-text); }
    )"));
    return card;
}

// The auth card must never be shorter than its content at the width it has.
// A word-wrapped label reports a one-line minimum height, so a short window
// compressed the card until the title row and the privacy banner were drawn on
// top of each other. Keeping a content-derived minimum makes the page's scroll
// area scroll instead, which is what the card was placed in for.
class CardFitter final : public QObject {
public:
    CardFitter(QFrame* card, QWidget* page)
        : QObject(card), card_(card), page_(page),
          designWidth_(card != nullptr ? card->maximumWidth() : 620) {}

    void apply() {
        if (card_ == nullptr || card_->layout() == nullptr || applying_) {
            return;
        }
        const QScopedValueRollback<bool> guard(applying_, true);
        QLayout* layout = card_->layout();
        // A wrapped title reads as a clipping bug even when it is not one: give
        // the card enough width for the heading on one line before deciding.
        // The page, not the card's host: the host is stretched to the card, so
        // it never reports the width the user actually has.
        const int pageWidth = page_ != nullptr ? page_->width() : 0;
        // A card wider than the page is simply cut off: the auth scroll area has
        // no horizontal scrollbar. Tighten the design cap to what fits.
        const int available = pageWidth > 0 ? std::max(320, pageWidth - 96) : designWidth_;
        const int hardCap = std::min(designWidth_ > 0 ? designWidth_ : 620, available);
        if (card_->maximumWidth() != hardCap) {
            card_->setMaximumWidth(hardCap);
        }
        if (auto* title = card_->findChild<QLabel*>(QStringLiteral("pageTitle"))) {
            const int titleWidth = title->fontMetrics().horizontalAdvance(title->text());
            const auto margins = layout->contentsMargins();
            const int neededWidth = std::max(500, titleWidth + 4 + margins.left() + margins.right());
            // One line for the heading whenever the window can hold it; below
            // that the title wraps and the card scrolls vertically.
            card_->setMinimumWidth(pageWidth == 0 || pageWidth >= neededWidth + 96
                    ? std::min(neededWidth, hardCap)
                    : 0);
        }
        // Cleared first: hiding the privacy banner has to be able to lower it.
        card_->setMinimumHeight(0);
        card_->setMaximumHeight(QWIDGETSIZE_MAX);
        layout->activate();
        const int width = card_->width() > 0 ? card_->width() : 560;
        // Max of both: heightForWidth(530) came out 2px short of what the label
        // rows actually need, which clipped the descenders of the title.
        int needed = layout->sizeHint().height();
        if (layout->hasHeightForWidth()) {
            needed = std::max(needed, layout->heightForWidth(width));
        }
        // Wrapped labels report a sizeHint two pixels shorter than the height
        // their own heightForWidth asks for, and a box layout hands them the
        // sizeHint: that was the clipped descender on the title. Floor each one.
        for (QLabel* label : card_->findChildren<QLabel*>(QString(), Qt::FindDirectChildrenOnly)) {
            if (label == nullptr || !label->isVisible() || !label->wordWrap()) {
                continue;
            }
            label->setMinimumHeight(0);
            const int labelWidth = label->width() > 0 ? label->width() : width - 84;
            label->setMinimumHeight(std::max(label->heightForWidth(labelWidth), 0));
        }
        layout->activate();
        needed = std::max(needed, layout->sizeHint().height());
        if (layout->hasHeightForWidth()) {
            needed = std::max(needed, layout->heightForWidth(width));
        }
        // Fixed, not a floor: with spare room the host layout handed the card its
        // own sizeHint, which was the 2px short one. The page's stretches take the
        // spare height instead, so the card is exactly as tall as its content.
        card_->setFixedHeight(std::max(needed, layout->minimumSize().height()));
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        Q_UNUSED(watched);
        if (applying_ || pending_) {
            return false;
        }
        switch (event->type()) {
        case QEvent::Resize:
        case QEvent::LayoutRequest:
        case QEvent::Show:
        case QEvent::Hide:
            // Deferred: resizing inside a layout request re-enters the layout.
            pending_ = true;
            QTimer::singleShot(0, this, [this] {
                pending_ = false;
                apply();
            });
            break;
        default:
            break;
        }
        return false;
    }

private:
    QFrame* card_{nullptr};
    QWidget* page_{nullptr};
    int designWidth_{620};
    bool applying_{false};
    bool pending_{false};
};

void placeCard(QWidget* page, QFrame* card) {
    // A short window scrolls the card instead of squeezing it: a compressed card
    // is what cut the bottom half off the path and password fields.
    auto* outer = new QVBoxLayout(page);
    outer->setContentsMargins(0, 0, 0, 0);
    auto* area = new QScrollArea(page);
    area->setObjectName(QStringLiteral("authScroll"));
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    area->viewport()->setAutoFillBackground(false);
    area->setStyleSheet(QStringLiteral(
        "QScrollArea#authScroll { background: transparent; border: none; }"));
    auto* host = new QWidget;
    host->setObjectName(QStringLiteral("authHost"));
    host->setStyleSheet(QStringLiteral("QWidget#authHost { background: transparent; }"));
    auto* inner = new QVBoxLayout(host);
    inner->setContentsMargins(48, 20, 48, 20);
    inner->addStretch();
    inner->addWidget(card, 0, Qt::AlignHCenter);
    inner->addStretch();
    area->setWidget(host);
    // Focus can move below the fold on a short setup page, including when
    // Enter advances from the path field to password confirmation.
    QObject::connect(qApp, &QApplication::focusChanged, area, [area, card](QWidget*, QWidget* next) {
        if (next && card->isAncestorOf(next) && area->isVisible())
            area->ensureWidgetVisible(next, 8, 12);
    });
    outer->addWidget(area);
    // The scroll area's own size hint is small, which let the window shrink to
    // below the card once the auth page was shown. Floor the window at the
    // card's MINIMUM size, not its preferred size: "sizeHint + 192" produced an
    // 812x520 slab that would not fit a small laptop screen, and a frame dragged
    // below the floor clipped the card's controls. Height beyond that scrolls.
    // QSize::grownBy is unavailable in the Windows build's Qt 5.12.
    auto* fitter = new CardFitter(card, page);
    card->installEventFilter(fitter);
    page->installEventFilter(fitter);
    fitter->apply();
    const QSize cardMinimum = card->minimumSizeHint();
    page->setMinimumWidth(cardMinimum.width() + 96);
}

core::Argon2Parameters selectedParameters(const int profile) {
    core::Argon2Parameters parameters;
    if (profile == 1) {
        parameters.memory_kib = 512U * 1024U;
        parameters.iterations = 4U;
        parameters.parallelism = 2U;
    }
    return parameters;
}

// Right-click sheet. Same dark rounded card as Settings, not the system menu.
class CommandPopup final : public QDialog {
public:
    explicit CommandPopup(QWidget* parent)
        : QDialog(parent, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint) {
        // The popup is its own top-level window, so it does not inherit the themed
        // palette of the window that opened it: in light theme it painted the
        // application's dark palette, i.e. a black card with black text.
        const QPalette themed = parent != nullptr ? parent->palette() : QApplication::palette();
        setPalette(themed);
        card_ = themed.color(QPalette::Base);
        border_ = card_.lightness() < 128 ? QColor(255, 255, 255, 30) : QColor(0, 0, 0, 20);
        setAttribute(Qt::WA_TranslucentBackground);
        setObjectName(QStringLiteral("commandPopup"));
        setMinimumWidth(236);
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(8, 8, 8, 8);
        layout->setSpacing(2);
        // Hug the commands: an unconstrained popup used to open as a large empty
        // card, which is what a black rectangle over the library turned out to be.
        layout->setSizeConstraint(QLayout::SetFixedSize);
        setAutoFillBackground(false);
        // Authored in the dark palette: the theme manager rewrites widget sheets
        // for light mode, and a hand-computed light colour would be rewritten too
        // (that is how a light card kept white labels).
        setStyleSheet(QStringLiteral(
            "QDialog#commandPopup { background: transparent; border: none; }"
            "QPushButton#menuCommand, QPushButton#menuDanger {"
            "  color: #f2f2f7; background: transparent; border: none;"
            "  border-radius: 5px; text-align: left; padding: 0 11px;"
            "  min-height: 36px; font-size: 10pt; }"
            "QPushButton#menuCommand:hover, QPushButton#menuCommand:focus { background: rgba(144,144,154,40); color: palette(text); }"
            "QPushButton#menuDanger { color: #ff453a; }"
            "QPushButton#menuDanger:hover { background: rgba(255, 69, 58, 42); }"));
    }

    QPushButton* addCommand(const QString& text, const int result, const bool danger = false) {
        auto* layout = static_cast<QVBoxLayout*>(this->layout());
        if (danger && layout->count() > 0) {
            auto* line = new QWidget(this);
            line->setFixedHeight(1);
            line->setAttribute(Qt::WA_StyledBackground, true);
            line->setStyleSheet(QStringLiteral("background: palette(mid); margin: 4px 8px;"));
            layout->addSpacing(4);
            layout->addWidget(line);
            layout->addSpacing(4);
        }
        auto* button = new QPushButton(text, this);
        button->setObjectName(danger
            ? QStringLiteral("menuDanger")
            : QStringLiteral("menuCommand"));
        button->setCursor(Qt::PointingHandCursor);
        button->setFocusPolicy(Qt::StrongFocus);
        button->setAutoDefault(false);
        button->setDefault(false);
        layout->addWidget(button);
        connect(button, &QPushButton::clicked, this, [this, result] { done(result); });
        return button;
    }

    [[nodiscard]] bool empty() const {
        return layout() == nullptr || layout()->count() == 0;
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(QPen(border_));
        painter.setBrush(card_);
        painter.drawRoundedRect(rect().adjusted(1, 1, -2, -2), 9, 9);
    }

private:
    QColor card_;
    QColor border_;
};

void fadeInWidget(QWidget* widget) {
    if (widget == nullptr || !widget->isVisible()) {
        return;
    }
    auto* effect = new QGraphicsOpacityEffect(widget);
    effect->setOpacity(0.0);
    widget->setGraphicsEffect(effect);
    auto* fade = new QPropertyAnimation(effect, "opacity", widget);
    fade->setDuration(220);
    fade->setStartValue(0.0);
    fade->setEndValue(1.0);
    fade->setEasingCurve(QEasingCurve::OutCubic);
    QObject::connect(fade, &QPropertyAnimation::finished, widget, [widget, effect] {
        QTimer::singleShot(0, widget, [widget, effect] {
            if (widget->graphicsEffect() == effect) {
                widget->setGraphicsEffect(nullptr);
            }
        });
    });
    fade->start(QAbstractAnimation::DeleteWhenStopped);
}

void fadeStack(QStackedWidget* stack, QWidget* next) {
    if (stack == nullptr || next == nullptr) {
        return;
    }
    if (stack->indexOf(next) < 0) {
        stack->addWidget(next);
    }
    const bool changed = stack->currentWidget() != next;
    stack->setCurrentWidget(next);
    if (!changed || !stack->isVisible()) {
        return;
    }
    auto* veil = new QWidget(stack);
    veil->setAttribute(Qt::WA_TransparentForMouseEvents);
    veil->setGeometry(stack->rect());
    veil->setStyleSheet(QStringLiteral("background-color: #000000;"));
    auto* effect = new QGraphicsOpacityEffect(veil);
    effect->setOpacity(0.72);
    veil->setGraphicsEffect(effect);
    veil->raise();
    veil->show();
    auto* fade = new QPropertyAnimation(effect, "opacity", veil);
    fade->setDuration(240);
    fade->setStartValue(0.72);
    fade->setEndValue(0.0);
    fade->setEasingCurve(QEasingCurve::OutCubic);
    QObject::connect(fade, &QPropertyAnimation::finished, veil, &QObject::deleteLater);
    fade->start(QAbstractAnimation::DeleteWhenStopped);
}

void slideInBar(QWidget* bar) {
    if (bar == nullptr) {
        return;
    }
    const int full = std::max(bar->sizeHint().height(), 48);
    bar->setMinimumHeight(0);
    bar->setMaximumHeight(0);
    auto* slide = new QPropertyAnimation(bar, "maximumHeight", bar);
    slide->setDuration(240);
    slide->setStartValue(0);
    slide->setEndValue(full);
    slide->setEasingCurve(QEasingCurve::OutCubic);
    QObject::connect(slide, &QPropertyAnimation::valueChanged, bar, [bar](const QVariant& value) {
        bar->setMinimumHeight(value.toInt());
    });
    QObject::connect(slide, &QPropertyAnimation::finished, bar, [bar, full] {
        bar->setFixedHeight(full);
    });
    slide->start(QAbstractAnimation::DeleteWhenStopped);
}

class TextPage final : public QWidget {
public:
    explicit TextPage(QWidget* parent = nullptr)
        : QWidget(parent) {
        setObjectName(QStringLiteral("textPage"));
        setAttribute(Qt::WA_StyledBackground);
        setStyleSheet(QStringLiteral("QWidget#textPage { background:palette(window); }"));
        auto* column = new QVBoxLayout(this);
        column->setContentsMargins(18, 14, 18, 16);
        column->setSpacing(10);
        auto* bar = new QHBoxLayout();
        back_ = new QPushButton(QStringLiteral("Back"), this);
        icons::withText(back_, QStringLiteral("arke/arrow-left"));
        back_->setCursor(Qt::PointingHandCursor);
        back_->setStyleSheet(QStringLiteral(
            "QPushButton { color: #2672c8; background: transparent; border: none;"
            " font: 600 13px \"Segoe UI\"; padding: 4px 2px; }"));
        title_ = new QLabel(this);
        title_->setStyleSheet(QStringLiteral(
            "color: palette(window-text); background: transparent; font: 600 15px \"Segoe UI\";"));
        bar->addWidget(back_);
        bar->addSpacing(8);
        bar->addWidget(title_, 1);
        save_ = new QPushButton(QStringLiteral("Save"), this);
        icons::withText(save_, QStringLiteral("check"));
        save_->setCursor(Qt::PointingHandCursor);
        save_->setStyleSheet(QStringLiteral(
            "QPushButton { color: white; background: #2672c8; border: none; border-radius: 8px;"
            " font: 600 13px \"Segoe UI\"; padding: 6px 14px; }"
            "QPushButton:disabled { background: #2c2c2e; color: #8e8e93; }"));
        bar->addWidget(save_);
        column->addLayout(bar);
        editor_ = new QPlainTextEdit(this);
        editor_->setReadOnly(true);
        editor_->setUndoRedoEnabled(true);
        editor_->setPlaceholderText(QStringLiteral("Start writing…"));
        editor_->setLineWrapMode(QPlainTextEdit::WidgetWidth);
        editor_->setStyleSheet(QStringLiteral(
            "QPlainTextEdit { background: palette(base); color: palette(text); border: 1px solid rgba(135,135,150,45); border-radius: 8px;"
            " font: 13px \"Cascadia Mono\", Consolas, monospace; padding: 16px;"
            " selection-background-color: #2672c8; }"));
        column->addWidget(editor_, 1);
        editor_->setAccessibleName(tr("Document text"));
        mode_ = new QLabel(this);
        mode_->setStyleSheet(QStringLiteral("background:transparent; color:palette(text); font:12px 'Segoe UI';"));
        bar->insertWidget(3, mode_);
        find_ = new QLineEdit(this);
        find_->setPlaceholderText(tr("Find in document"));
        find_->setAccessibleName(tr("Find in document"));
        find_->addAction(icons::lucide(QStringLiteral("arke/search")), QLineEdit::LeadingPosition);
        find_->setClearButtonEnabled(true);
        find_->hide();
        column->insertWidget(1, find_);
        auto* findButton = new QPushButton(this);
        icons::apply(findButton, QStringLiteral("arke/search"));
        findButton->setToolTip(tr("Find in document (Ctrl+F)"));
        findButton->setAccessibleName(findButton->toolTip());
        findButton->setProperty("quiet", true);
        bar->insertWidget(4, findButton);
        auto* search = new QShortcut(QKeySequence::Find, this);
        search->setContext(Qt::WidgetWithChildrenShortcut);
        connect(search, &QShortcut::activated, findButton, &QPushButton::click);
        connect(findButton, &QPushButton::clicked, this, [this] {
            find_->show();
            find_->setFocus();
            find_->selectAll();
        });
        auto* escape = new QShortcut(QKeySequence(Qt::Key_Escape), find_);
        escape->setContext(Qt::WidgetShortcut);
        connect(escape, &QShortcut::activated, this, [this] {
            find_->hide();
            editor_->setFocus();
        });
        connect(find_, &QLineEdit::returnPressed, this, [this] {
            if (find_->text().isEmpty()) return;
            if (!editor_->find(find_->text())) {
                const auto previous = editor_->textCursor();
                editor_->moveCursor(QTextCursor::Start);
                if (!editor_->find(find_->text())) {
                    editor_->setTextCursor(previous);
                    find_->selectAll();
                    QApplication::beep();
                }
            }
        });
        auto* save = new QShortcut(QKeySequence::Save, this);
        save->setContext(Qt::WidgetWithChildrenShortcut);
        connect(save, &QShortcut::activated, save_, &QPushButton::click);
    }

    QPushButton* backButton() const { return back_; }

    QPushButton* saveButton() const { return save_; }

    int bump() { return ++generation_; }

    int generation() const { return generation_; }

    void showDocument(const QString& title, const QString& body, const bool editable) {
        title_->setTextFormat(Qt::PlainText);
        title_->setText(title);
        title_->setToolTip(title);
        mode_->setText(editable ? tr("Editing") : tr("Read only"));
        find_->clear();
        find_->hide();
        saved_ = body;
        editor_->setReadOnly(!editable);
        editor_->setUndoRedoEnabled(editable);
        save_->setVisible(editable);
        save_->setEnabled(editable);
        editor_->setPlainText(body);
        editor_->moveCursor(QTextCursor::Start);
    }

    QString documentText() const { return editor_->toPlainText(); }

    bool dirty() const { return editor_->toPlainText() != saved_; }

    void markSaved() { saved_ = editor_->toPlainText(); }

    void setBusy(const bool busy) {
        save_->setEnabled(!busy && save_->isVisible());
        editor_->setReadOnly(busy || !save_->isVisible());
    }

private:
    QPushButton* back_{nullptr};
    QPushButton* save_{nullptr};
    QLabel* title_{nullptr};
    QLabel* mode_{nullptr};
    QLineEdit* find_{nullptr};
    QPlainTextEdit* editor_{nullptr};
    QString saved_;
    int generation_{0};
};

void placePopup(QDialog* popup, const QPoint& globalPosition) {
    popup->adjustSize();
    QPoint position = globalPosition;
    if (QScreen* screen = QGuiApplication::screenAt(globalPosition)) {
        const QRect area = screen->availableGeometry();
        if (position.x() + popup->width() > area.right()) {
            position.setX(std::max(area.left(), area.right() - popup->width() - 4));
        }
        if (position.y() + popup->height() > area.bottom()) {
            position.setY(std::max(area.top(), area.bottom() - popup->height() - 4));
        }
    }
    popup->move(position);
}

} // namespace

struct VaultOperationResult {
    bool succeeded{false};
    // The sync keys, derived inside the worker while the password is still in
    // hand. Empty when the derivation failed; the vault still opens, sync then
    // says it is locked.
    sync::Keys keys;
    // The vault was already open for a swap. The password checked out, so the
    // same vault stays in place instead of being opened a second time.
    bool resumed{false};
    std::unique_ptr<core::Vault> vault;
    core::VaultError error;
};

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent), autoLockTimer_(new QTimer(this)),
      cloudState_(std::make_unique<CloudState>()), galleryCache_(std::make_unique<GalleryCache>()) {
    galleryPool_ = new QThreadPool(this);
    galleryPool_->setMaxThreadCount(2);
    transferRefreshTimer_ = new QTimer(this);
    transferRefreshTimer_->setSingleShot(true);
    transferRefreshTimer_->setInterval(120);
    connect(transferRefreshTimer_, &QTimer::timeout, this, [this] { refreshTransfers(); });
    setWindowTitle(QStringLiteral("Mega Vault Protect"));
#if defined(Q_OS_WIN) || (defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID))
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint
        | Qt::WindowSystemMenuHint | Qt::WindowMinimizeButtonHint
        | Qt::WindowMaximizeButtonHint | Qt::WindowCloseButtonHint);
#endif
    resize(1080, 700);
    setMinimumSize(780, 520);
    setAcceptDrops(true); // drag & drop video import

    autoLockTimer_->setSingleShot(true);
    searchTimer_ = new QTimer(this);
    searchTimer_->setSingleShot(true);
    searchTimer_->setInterval(180);
    connect(searchTimer_, &QTimer::timeout, this, [this] { refreshGallery(); });
    updateCheckTimer_ = new QTimer(this);
    updateCheckTimer_->setInterval(6 * 60 * 60 * 1000);
    connect(updateCheckTimer_, &QTimer::timeout, this, [this] { beginUpdateCheck(); });
    connect(autoLockTimer_, &QTimer::timeout, this, [this] {
        // Never auto-lock in the middle of an import/restore/remove batch:
        // lock() blocks on the vault mutex a worker currently holds and the
        // batch would fail with "vault is locked".
        // A running share keeps its own vault, so locking this window does
        // not cut the phone off. Skip only while a batch holds the UI vault.
        if (!batchBusy_) {
            // Idle lock is not a user gesture: no dialog, always hard lock.
            interactiveLock_ = false;
            lockVault();
        }
    });
    // Batch worker thread for imports/restores: the UI thread never blocks;
    // progress and completion arrive as queued signals.
    batchThread_ = new QThread(this);
    batchWorker_ = new BatchWorker();
    batchWorker_->moveToThread(batchThread_);
    connect(batchThread_, &QThread::finished, batchWorker_, &QObject::deleteLater);
    connect(batchWorker_, &BatchWorker::progress, this,
        [this](const qlonglong done, const qlonglong total) {
            if (progressBar_ != nullptr && total > 0) {
                progressBar_->setRange(0, 1000);
                progressBar_->setValue(static_cast<int>((done * 1000) / total));
            }
            if (peerCopyActive_ && total > 0) {
                for (auto& job : transfers_) {
                    if (job.state == TransferJob::Running && job.kind == TransferJob::Kind::Peer) {
                        job.bytesDone = done;
                        job.bytesTotal = total;
                        job.percent = static_cast<int>((done * 100) / total);
                        break;
                    }
                }
                scheduleTransfersRefresh();
            }
        });
    connect(batchWorker_, &BatchWorker::fileFinished, this,
        [this](const int done, const int total) {
            showStatus(QStringLiteral("%1 %2 / %3…")
                .arg(batchLabel_, QString::number(done), QString::number(total)), false);
            if (peerCopyActive_) {
                for (auto& job : transfers_) {
                    if (job.state == TransferJob::Running && job.kind == TransferJob::Kind::Peer) {
                        job.filesDone = done;
                        job.filesTotal = total;
                        break;
                    }
                }
                scheduleTransfersRefresh();
            }
        });
    connect(batchWorker_, &BatchWorker::videoArrived, this,
        [this](const qlonglong id, const QString& name, const qlonglong size,
            const qlonglong folderId, const qlonglong importedAt) {
            revealVideo(id, name, size, folderId, importedAt);
        });
    connect(batchWorker_, &BatchWorker::folderArrived, this,
        [this](const qlonglong id, const qlonglong parentId, const QString& name) {
            revealFolder(id, parentId, name);
        });
    connect(batchWorker_, &BatchWorker::finished, this,
        [this](const bool ok, const QString& message, const int count) {
            finishBatch(ok, message, count);
        });
    batchThread_->start();
    importServer_ = new QLocalServer(this);
    connect(importServer_, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket* socket = importServer_->nextPendingConnection()) {
            connect(socket, &QLocalSocket::disconnected, this, [this, socket] {
                const QString text = QString::fromUtf8(socket->readAll());
                socket->deleteLater();
                QStringList paths;
                const auto lines = text.split(QLatin1Char('\n'), QString::SkipEmptyParts);
                for (const QString& line : lines) {
                    if (line != QStringLiteral("ACTIVATE")) {
                        paths.push_back(line);
                    }
                }
                if (paths.isEmpty()) {
                    showNormal();
                    raise();
                    activateWindow();
                } else {
                    acceptExternalPaths(paths);
                }
            });
        }
    });
    const QString inbox = QStringLiteral("MegaVaultProtect.inbox");
    QLocalServer::removeServer(inbox);
    importServer_->listen(inbox);
    qApp->installEventFilter(this);

    buildInterface();

    QSettings settings;
    const auto remembered = pathFromText(settings.value(QStringLiteral("vault/location")).toString());
    if (!remembered.empty() && core::Vault::exists(remembered)) {
        showLogin(remembered);
    } else {
        showSetup();
    }
}

MainWindow::~MainWindow() {
    if (cloudState_) {
        clearCloudSessions();
        if (cloudState_->cancel) cloudState_->cancel->store(true);
    }
    for (auto& job : transfers_) {
        if (job.stop) job.stop->store(true);
        if (job.paused) job.paused->store(false);
    }
    if (pluginMusic_) pluginMusic_->setVault({});
    if (extensionTools_) extensionTools_->stopAndClear();
    closeSync();
    qApp->removeEventFilter(this);
    if (shareServer_) {
        shareServer_->setOnRunning({});
        shareServer_.reset();
    }
    // The player is an unparented top-level window (so it can be covered by
    // the main window), so close it explicitly to stop its worker thread
    // before the vault goes away.
    if (playerWindow_ != nullptr) {
        playerWindow_->close();
    }
    if (pdfWindow_ != nullptr) {
        pdfWindow_->close();
    }
    if (musicWindow_ != nullptr) {
        musicWindow_->close();
    }
    // Stop the batch worker before the vault goes away: quit the event loop,
    // then wait for the current batch item to finish (bounded).
    if (batchThread_ != nullptr) {
        batchThread_->quit();
        batchThread_->wait(5000);
    }
    if (adminWatcher_ != nullptr) {
        adminWatcher_->waitForFinished();
    }
    if (tagEditorWatcher_ != nullptr) {
        tagEditorWatcher_->waitForFinished();
    }
    if (vault_) {
        vault_->lock();
    }
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    if ((event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick)
        && windowHandle() && !isFullScreen()) {
        auto* widget = qobject_cast<QWidget*>(watched);
        auto* mouse = static_cast<QMouseEvent*>(event);
        if (widget && widget->window() == this && mouse->button() == Qt::LeftButton) {
            if (event->type() == QEvent::MouseButtonPress && startEdgeResize(this, mouse)) return true;
            if (widget == captionBar_ || widget == explorerCaption_) {
                if (event->type() == QEvent::MouseButtonDblClick) {
                    if (isMaximized()) showNormal();
                    else showMaximized();
                    return true;
                }
                return windowHandle()->startSystemMove();
            }
        }
    }
#endif
    if (handleExplorerDrag(watched, event)) {
        return true;
    }
    if ((event->type() == QEvent::MouseButtonRelease || event->type() == QEvent::MouseButtonDblClick)
        && explorer_ != nullptr
        && vault_ && vault_->is_unlocked() && !pluginFolder_) {
        auto* mouse = static_cast<QMouseEvent*>(event);
        const bool middle = event->type() == QEvent::MouseButtonRelease && mouse->button() == Qt::MiddleButton;
        const bool ctrlDouble = event->type() == QEvent::MouseButtonDblClick
            && mouse->button() == Qt::LeftButton && mouse->modifiers().testFlag(Qt::ControlModifier);
        if (middle || ctrlDouble) {
            std::int64_t folderId = -1;
            QModelIndex target;
            const QPoint global = mouse->globalPos();
            for (auto* view : {static_cast<QAbstractItemView*>(detailsTree_),
                               static_cast<QAbstractItemView*>(iconList_),
                               static_cast<QAbstractItemView*>(folderTree_)}) {
                if (!view || (watched != view && watched != view->viewport())) continue;
                target = view->indexAt(view->viewport()->mapFromGlobal(global));
                if (target.isValid()) target = target.siblingAtColumn(0);
                break;
            }
            if (!target.isValid()) return false;
            const int kind = target.data(Qt::UserRole + 12).toInt();
            const auto role = target.data(Qt::UserRole).toLongLong();
            if (target.model() == folderTree_->model()) folderId = role;
            else if (kind == 1) folderId = -role;
            else if (kind == 2) folderId = role;
            else if (kind == kKindRemoteFolder || kind == kKindNetwork) {
                const auto server = kind == kKindNetwork ? target.data(kNetworkIdRole).toString() : vaultNavigationId();
                const auto path = target.data(kRemotePathRole).toString();
                explorer_->openPlaceInNewTab({currentFolderId_, server, path, target.data(Qt::UserRole + 1).toString()});
                return true;
            }
            if (folderId >= 0) {
                explorer_->openInNewTab(folderId);
                return true;
            }
        }
    }
    if (galleryStack_ != nullptr && watched == galleryStack_->parentWidget()
        && event->type() == QEvent::Resize) {
        layoutLibraryChrome();
    }
    if (event->type() == QEvent::Resize
        && ((iconList_ != nullptr && watched == iconList_->viewport())
            || (detailsTree_ != nullptr && watched == detailsTree_->viewport()))) {
        decorateVisible();
    }
    if (event->type() == QEvent::KeyPress && vault_ && vault_->is_unlocked()) {
        const auto* key = static_cast<QKeyEvent*>(event);
        if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)
            && key->modifiers() == Qt::NoModifier) {
            QWidget* focus = QApplication::focusWidget();
            bool inGallery = false;
            for (QWidget* widget = focus; widget != nullptr; widget = widget->parentWidget()) {
                if (qobject_cast<QLineEdit*>(widget) != nullptr
                    || qobject_cast<QComboBox*>(widget) != nullptr
                    || qobject_cast<QPushButton*>(widget) != nullptr) {
                    inGallery = false;
                    break;
                }
                if (widget == detailsTree_ || widget == iconList_) {
                    inGallery = true;
                    break;
                }
            }
            if (inGallery) {
                const int kind = selectedGalleryKind();
                if (pluginFolder_) {
                    // Enter is the keyboard's double-click, including inside the
                    // provider folder's albums and song rows.
                    int entry = -1;
                    QListWidgetItem* current = iconList_ != nullptr ? iconList_->currentItem() : nullptr;
                    if (current != nullptr && current->isSelected()) {
                        entry = current->data(Qt::UserRole + 21).toInt();
                    }
                    if (handlePluginRow(kind, entry)) {
                        return true;
                    }
                }
                if (kind == 1 || kind == 2 || isSharedLibrary(kind)) {
                    activateCurrentItem();
                    return true;
                }
                const std::int64_t videoId = selectedVideoId();
                if (videoId >= 0) {
                    beginPlayback(videoId);
                    return true;
                }
            }
        }
        if (galleryHasFocus()
            && key->key() == Qt::Key_F2 && key->modifiers() == Qt::NoModifier) {
            if (networkMode_) {
                QString path;
                if (galleryStack_->currentWidget() == detailsTree_) {
                    auto* item = detailsTree_->currentItem();
                    if (item != nullptr) path = item->data(0, kRemotePathRole).toString();
                } else if (iconList_ != nullptr) {
                    auto* item = iconList_->currentItem();
                    if (item != nullptr) path = item->data(kRemotePathRole).toString();
                }
                if (!path.isEmpty()) {
                    for (const auto& entry : networkBrowser_->entries()) {
                        if (entry.path == path) { beginCloudRename(entry); break; }
                    }
                }
                return true;
            }
            const int kind = selectedGalleryKind();
            if (kind == 1) {
                const qlonglong role = galleryStack_->currentWidget() == detailsTree_
                    ? detailsTree_->currentItem()->data(0, Qt::UserRole).toLongLong()
                    : iconList_->currentItem()->data(Qt::UserRole).toLongLong();
                beginRenameFolder(-role);
                return true;
            }
            const std::int64_t videoId = selectedVideoId();
            if (videoId > 0) {
                beginRenameVideo(videoId);
                return true;
            }
        }
        if (galleryHasFocus()
            && key->key() == Qt::Key_Delete && key->modifiers() == Qt::NoModifier) {
            if (networkMode_) {
                networkTransfer(11);
                return true;
            }
            std::vector<std::int64_t> folder_ids;
            const auto take = [&folder_ids](const int kind, const qlonglong role) {
                if (kind == 1 && role < 0) {
                    folder_ids.push_back(-role);
                }
            };
            if (galleryStack_->currentWidget() == detailsTree_) {
                for (auto* item : detailsTree_->selectedItems()) {
                    take(item->data(0, Qt::UserRole + 12).toInt(),
                        item->data(0, Qt::UserRole).toLongLong());
                }
            } else {
                for (auto* item : iconList_->selectedItems()) {
                    take(item->data(Qt::UserRole + 12).toInt(),
                        item->data(Qt::UserRole).toLongLong());
                }
            }
            const auto videos = selectedVideoIds();
            if (!folder_ids.empty() && videos.empty() && folder_ids.size() == 1U) {
                beginRemoveFolder(folder_ids.front());
                return true;
            }
            std::unordered_set<qlonglong> inside_files;
            if (!folder_ids.empty()) {
                InWindowSheet confirm(this);
                confirm.setTitle(QStringLiteral("Remove"));
                confirm.setMessage(videos.empty()
                    ? QStringLiteral("Delete %1 folder(s) and everything inside them? This cannot be undone.")
                        .arg(folder_ids.size())
                    : QStringLiteral("Delete the selected folders, the files inside them, and the selected items? This cannot be undone."));
                confirm.addButton(QStringLiteral("Cancel"), 0, false, QStringLiteral("x"));
                confirm.addButton(QStringLiteral("Delete"), 1, true, QStringLiteral("trash"));
                if (confirm.run() != 1) {
                    return true;
                }
                if (!videos.empty()) {
                    auto listed = vault_->list_videos();
                    if (listed) {
                        std::vector<std::int64_t> tree(folder_ids.begin(), folder_ids.end());
                        for (std::size_t index = 0; index < tree.size(); ++index) {
                            for (const auto& folder : folders_) {
                                if (folder.parent_id == tree[index]) {
                                    tree.push_back(folder.id);
                                }
                            }
                        }
                        for (const auto& video : listed.value()) {
                            if (std::find(tree.begin(), tree.end(), video.folder_id) != tree.end()) {
                                inside_files.insert(static_cast<qlonglong>(video.id));
                            }
                        }
                    }
                }
                for (const auto folder_id : folder_ids) {
                    auto removed = vault_->remove_folder(folder_id);
                    if (!removed) {
                        setError(galleryStatus_, vaultErrorText(removed.error()));
                        galleryStatus_->setVisible(true);
                        refreshGallery();
                        return true;
                    }
                }
                if (currentFolderId_ != 0) {
                    bool still = false;
                    for (const auto& folder : folders_) {
                        if (folder.id == currentFolderId_) {
                            still = true;
                        }
                    }
                    for (const auto folder_id : folder_ids) {
                        if (folder_id == currentFolderId_) {
                            still = false;
                        }
                    }
                    if (!still) {
                        currentFolderId_ = 0;
                    }
                }
            }
            if (folder_ids.empty() && videos.empty()) {
                return false;
            }
            if (!videos.empty()) {
                // Files that lived in a folder just deleted are already gone.
                if (galleryStack_->currentWidget() == detailsTree_) {
                    for (auto* item : detailsTree_->selectedItems()) {
                        if (item->data(0, Qt::UserRole + 12).toInt() != 0) {
                            continue;
                        }
                        if (inside_files.count(item->data(0, Qt::UserRole).toLongLong()) != 0) {
                            item->setSelected(false);
                        }
                    }
                } else if (iconList_ != nullptr) {
                    for (auto* item : iconList_->selectedItems()) {
                        if (item->data(Qt::UserRole + 12).toInt() != 0) {
                            continue;
                        }
                        if (inside_files.count(item->data(Qt::UserRole).toLongLong()) != 0) {
                            item->setSelected(false);
                        }
                    }
                }
                if (!selectedVideoIds().empty()) {
                    beginRemoveSelected(folder_ids.empty());
                } else {
                    refreshGallery();
                }
            } else {
                refreshGallery();
            }
            return true;
        }
        if (galleryHasFocus()
            && key->key() == Qt::Key_N
            && key->modifiers() == (Qt::ControlModifier | Qt::ShiftModifier)) {
            beginNewFolder();
            return true;
        }
        if (galleryHasFocus() && key->modifiers() == Qt::ControlModifier) {
            if (key->key() == Qt::Key_X) {
                cutSelection();
                return true;
            }
            if (key->key() == Qt::Key_V) {
                pasteCutSelection();
                return true;
            }
            if (key->key() == Qt::Key_C) {
                copySelection();
                return true;
            }
        }
        // Escape drops a pending cut, the way Explorer cancels a cut.
        if (galleryHasFocus() && key->key() == Qt::Key_Escape && (!cutItems_.empty()
                || !galleryCache_->copiedLocal.isEmpty() || !galleryCache_->copiedRemote.isEmpty())) {
            clearCut();
            showStatus(tr("Clipboard cleared."), false);
            return true;
        }
        if (galleryHasFocus() && key->key() == Qt::Key_Left
            && key->modifiers() == Qt::AltModifier) {
            if (networkMode_ && explorer_) {
                explorer_->goBack();
                return true;
            }
            goUpFolder();
            return true;
        }
        if (galleryHasFocus() && key->key() == Qt::Key_F5
            && key->modifiers() == Qt::NoModifier) {
            refreshGallery();
            return true;
        }
        if (key->key() == Qt::Key_Backspace && key->modifiers() == Qt::NoModifier) {
            QWidget* focus = QApplication::focusWidget();
            for (QWidget* widget = focus; widget != nullptr; widget = widget->parentWidget()) {
                if (qobject_cast<QLineEdit*>(widget) != nullptr) {
                    break;
                }
                if (widget == detailsTree_ || widget == iconList_) {
                    if (networkMode_) {
                        goUpFolder();
                        return true;
                    }
                    if (currentFolderId_ != 0) {
                        std::int64_t parent = 0;
                        for (const auto& folder : folders_) {
                            if (folder.id == currentFolderId_) {
                                parent = folder.parent_id;
                                break;
                            }
                        }
                        openFolder(parent);
                    }
                    return true;
                }
            }
        }
    }
    if (vault_ && vault_->is_unlocked()) {
        switch (event->type()) {
        case QEvent::KeyPress:
        case QEvent::MouseButtonPress:
        case QEvent::Wheel:
        case QEvent::TouchBegin:
            resetAutoLock();
            break;
        default:
            break;
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::changeEvent(QEvent* event) {
    if (event->type() == QEvent::PaletteChange) {
        // Overlay widgets paint themselves from a stylesheet, so a theme switch
        // has to repaint the provider row buttons as well.
        syncPluginRowButtons();
        // Row art is a pixmap painted with the palette; rebuild the folder so a
        // song's plate follows the new theme instead of keeping the old one.
        if (pluginFolder_) rebuildPluginFolder();
    }
    if (event->type() == QEvent::WindowStateChange) {
        updateCaption();
        if (isMinimized() && musicWindow_ != nullptr) {
            musicWindow_->showWhileMinimized();
        }
    }
    QMainWindow::changeEvent(event);
}

void MainWindow::showEvent(QShowEvent* event) {
    QMainWindow::showEvent(event);
    layoutInstagramGrid(iconList_);
#ifdef Q_OS_WIN
    if (!frameReady_) {
        frameReady_ = true;
        HWND hwnd = reinterpret_cast<HWND>(winId());
        LONG_PTR style = GetWindowLongPtr(hwnd, GWL_STYLE);
        style |= WS_THICKFRAME | WS_CAPTION | WS_MAXIMIZEBOX | WS_MINIMIZEBOX | WS_SYSMENU;
        SetWindowLongPtr(hwnd, GWL_STYLE, style);
        const MARGINS shadow{0, 0, 0, 1};
        DwmExtendFrameIntoClientArea(hwnd, &shadow);
        const int corner = 2; // DWMWCP_ROUND, Windows 11
        DwmSetWindowAttribute(hwnd, 33, &corner, sizeof(corner));
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
            SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
#endif
}

bool MainWindow::nativeEvent(const QByteArray& eventType, void* message, long* result) {
#ifdef Q_OS_WIN
    if (eventType == "windows_generic_MSG") {
        auto* msg = static_cast<MSG*>(message);
        if (msg->message == WM_NCCALCSIZE && msg->wParam == TRUE) {
            // The system hands a maximized window a rect that spills past the
            // monitor. Inset it by the frame so it sits on the work area
            // instead of sliding under the taskbar or leaving a gap.
            if (IsZoomed(msg->hwnd)) {
                auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(msg->lParam);
                const int pad = GetSystemMetrics(SM_CXFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);
                params->rgrc[0].left += pad;
                params->rgrc[0].top += pad;
                params->rgrc[0].right -= pad;
                params->rgrc[0].bottom -= pad;
            }
            *result = 0;
            return true;
        }
        if (msg->message == WM_NCHITTEST) {
            // Native screen coordinates are physical pixels. Convert relative
            // to this HWND first, including on monitors with a different scale.
            POINT point{GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam)};
            if (!ScreenToClient(msg->hwnd, &point)) return false;
            const qreal scale = devicePixelRatioF();
            const QPoint pos(qFloor(point.x / scale), qFloor(point.y / scale));
            const bool zoomed = IsZoomed(msg->hwnd);
            QWidget* caption = explorerCaption_ && explorerCaption_->isVisible()
                ? explorerCaption_ : captionBar_;
            const bool movable = caption && caption->isVisible() && !isFullScreen()
                && caption->rect().contains(caption->mapFrom(this, pos));
            if (movable) {
                // A native caption must never steal a click or text selection.
                QWidget* hit = caption->childAt(caption->mapFrom(this, pos));
                for (; hit && hit != caption; hit = hit->parentWidget()) {
                    if (qobject_cast<QAbstractButton*>(hit) || qobject_cast<QLineEdit*>(hit)
                        || qobject_cast<QTabBar*>(hit)) {
                        *result = HTCLIENT;
                        return true;
                    }
                }
            }
            if (!zoomed && !isFullScreen()) {
                constexpr int border = 6;
                const bool left = pos.x() < border;
                const bool right = pos.x() >= width() - border;
                const bool bottom = pos.y() >= height() - border;
                if (pos.y() < border) {
                    *result = left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
                    return true;
                }
                if (bottom && left) { *result = HTBOTTOMLEFT; return true; }
                if (bottom && right) { *result = HTBOTTOMRIGHT; return true; }
                if (left) { *result = HTLEFT; return true; }
                if (right) { *result = HTRIGHT; return true; }
                if (bottom) { *result = HTBOTTOM; return true; }
            }
            if (movable) {
                *result = HTCAPTION;
                return true;
            }
        }
        if (msg->message == WM_GETMINMAXINFO) {
            auto* info = reinterpret_cast<MINMAXINFO*>(msg->lParam);
            info->ptMinTrackSize.x = minimumWidth();
            info->ptMinTrackSize.y = minimumHeight();
            return false;
        }
    }
#endif
    return QMainWindow::nativeEvent(eventType, message, result);
}

void MainWindow::addCaptionButtons(QWidget* host, QHBoxLayout* row) {
    auto* minimize = new CaptionButton(CaptionGlyph::Minimize, host);
    auto* maximize = new CaptionButton(CaptionGlyph::Maximize, host);
    auto* closeButton = new CaptionButton(CaptionGlyph::Close, host);
    minimize->setObjectName(QStringLiteral("captionMinimize"));
    maximize->setObjectName(QStringLiteral("captionMaximize"));
    closeButton->setObjectName(QStringLiteral("captionClose"));
    for (auto* button : {minimize, maximize, closeButton}) row->addWidget(button);
    connect(minimize, &QAbstractButton::clicked, this, &QWidget::showMinimized);
    connect(maximize, &QAbstractButton::clicked, this, [this] {
        if (isMaximized()) showNormal();
        else showMaximized();
    });
    connect(closeButton, &QAbstractButton::clicked, this, &QWidget::close);
}

void MainWindow::updateCaption() {
    if (!captionBar_) return;
    const bool explorerPage = explorerCaption_ && unlockedPage_
        && pages_->currentWidget() == unlockedPage_ && contentStack_->currentWidget() == pages_
        && !explorerCaption_->isHidden();
    captionBar_->setVisible(!isFullScreen() && !explorerPage);
    for (QWidget* host : {captionBar_, explorerCaption_}) {
        if (!host) continue;
        auto* button = host->findChild<QAbstractButton*>(QStringLiteral("captionMaximize"));
        if (button) static_cast<CaptionButton*>(button)->setGlyph(
            isMaximized() ? CaptionGlyph::Restore : CaptionGlyph::Maximize);
    }
}

void MainWindow::buildInterface() {
    pluginHost_ = new PluginHost({}, this);
    connect(pluginHost_, &PluginHost::changed, this, [this] {
        bool music = false, tools = false;
        for (const auto& manifest : pluginHost_->manifests()) {
            music |= pluginProtocolIsMusic(manifest.protocol) && pluginHost_->enabled(manifest.id);
            tools |= manifest.protocol=="megavault-actions-v1" && pluginHost_->enabled(manifest.id);
        }
        // Music is part of the vault library; provider pages stay in Extensions.
        if (pluginMusicButton_) pluginMusicButton_->setVisible(true);
        if (extensionToolsButton_) extensionToolsButton_->setVisible(tools);
        if (!music && pluginMusic_ && contentStack_->currentWidget() == pluginMusic_) {
            if (musicLibrary_ != nullptr && contentStack_->indexOf(musicLibrary_) >= 0) {
                fadeStack(contentStack_, musicLibrary_);
            } else {
                contentStack_->setCurrentWidget(pages_);
            }
        }
        if (!tools && extensionTools_ && contentStack_->currentWidget() == extensionTools_) contentStack_->setCurrentWidget(pages_);
    });
    connect(pluginHost_, &PluginHost::openRequested, this, [this](const QString& id) {
        for(const auto& m:pluginHost_->manifests())if(m.id==id) {
            if(m.protocol=="monochrome-tracks-v1")openPluginMusic();
            else if(m.protocol=="soundcloud-tracks-v1")openSoundCloud();
            else openExtensionTools(id);
            return;
        }
    });
    auto* shell = new QWidget(this);
    auto* shellLayout = new QVBoxLayout(shell);
    shellLayout->setContentsMargins(0, 0, 0, 0);
    shellLayout->setSpacing(0);

#if defined(Q_OS_WIN) || (defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID))
    captionBar_ = new QWidget(shell);
    captionBar_->setFixedHeight(44);
    captionBar_->setObjectName(QStringLiteral("captionBar"));
    captionBar_->setAttribute(Qt::WA_StyledBackground, true);
    captionBar_->setStyleSheet(QStringLiteral(
        "QWidget#captionBar { background: palette(button); border-bottom: 1px solid rgba(135,135,145,35); }"));
    auto* captionLayout = new QHBoxLayout(captionBar_);
    captionLayout->setContentsMargins(14, 0, 0, 0);
    captionLayout->setSpacing(0);
    auto* mark = new QLabel(captionBar_);
    mark->setPixmap(QIcon(QStringLiteral(":/icons/app.png")).pixmap(18,18));
    mark->setAttribute(Qt::WA_TransparentForMouseEvents);
    captionLayout->addWidget(mark);
    captionLayout->addSpacing(10);
    auto* captionTitle = new QLabel(QStringLiteral("Mega Vault Protect"), captionBar_);
    captionTitle->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    QFont captionFont(QStringLiteral("Segoe UI"));
    captionFont.setPointSize(9);
    captionTitle->setFont(captionFont);
    captionTitle->setStyleSheet(QStringLiteral("color: palette(text); background: transparent;"));
    captionLayout->addWidget(captionTitle);
    captionLayout->addStretch(1);
    addCaptionButtons(captionBar_, captionLayout);
    shellLayout->addWidget(captionBar_);
#endif

    contentStack_ = new QStackedWidget(shell);
    pages_ = new QStackedWidget(contentStack_);
    setupPage_ = buildSetupPage();
    loginPage_ = buildLoginPage();
    unlockedPage_ = buildUnlockedPage();
    pages_->addWidget(setupPage_);
    pages_->addWidget(loginPage_);
    pages_->addWidget(unlockedPage_);
    contentStack_->addWidget(pages_);
    shellLayout->addWidget(contentStack_, 1);
    setCentralWidget(shell);
    connect(pages_, &QStackedWidget::currentChanged, this, &MainWindow::updateCaption);
    connect(contentStack_, &QStackedWidget::currentChanged, this, &MainWindow::updateCaption);
    updateCaption();
}

QWidget* MainWindow::buildSetupPage() {
    auto* page = new VaultEntryPage(this);
    auto* card = cardFor(page);
    auto* layout = new QVBoxLayout(card);
    addEntryHeader(layout, QStringLiteral("Create your vault"),
        QStringLiteral("Choose where to store your files. Save your password somewhere safe. "
                       "You can’t recover it if you lose it."));

    auto* locationHost = new QWidget(card);
    auto* locationRow = new QHBoxLayout(locationHost);
    locationRow->setContentsMargins(0, 0, 0, 0);
    setupLocation_ = new QLineEdit(locationHost);
    setupLocation_->setPlaceholderText(QStringLiteral("Choose a folder for the new vault"));
    setupLocation_->setTextMargins(10, 0, 8, 0);
    setupLocation_->setCursorPosition(0);
    auto* browse = new QPushButton(QStringLiteral("Browse…"), locationHost);
    icons::withText(browse, QStringLiteral("arke/folder"));
    locationRow->addWidget(setupLocation_, 1);
    locationRow->addWidget(browse);
    configureAuthRow(locationHost, setupLocation_, browse);
    addFieldLabel(layout, setupLocation_, QStringLiteral("Vault folder"));
    layout->addWidget(locationHost);

    setupPassword_ = new QLineEdit(card);
    setupPassword_->setEchoMode(QLineEdit::Password);
    setupPassword_->setPlaceholderText(QStringLiteral("Choose a password"));
    setupConfirmation_ = new QLineEdit(card);
    setupConfirmation_->setEchoMode(QLineEdit::Password);
    setupConfirmation_->setObjectName(QStringLiteral("confirmVaultPassword"));
    setupPassword_->setObjectName(QStringLiteral("newVaultPassword"));
    setupConfirmation_->setPlaceholderText(QStringLiteral("Repeat your password"));
    addFieldLabel(layout, setupPassword_, QStringLiteral("Password"));
    layout->addWidget(setupPassword_);
    addFieldLabel(layout, setupConfirmation_, QStringLiteral("Confirm password"));
    layout->addWidget(setupConfirmation_);

    securityProfile_ = new QComboBox(card);
    securityProfile_->addItem(QStringLiteral("Balanced — 256 MiB, 3 iterations"));
    securityProfile_->addItem(QStringLiteral("High security — 512 MiB, 4 iterations"));
    addFieldLabel(layout, securityProfile_, QStringLiteral("Encryption strength"));
    layout->addWidget(securityProfile_);

    setupError_ = errorLabel(card);
    layout->addWidget(setupError_);

    createButton_ = new QPushButton(QStringLiteral("Create vault"), card);
    icons::withText(createButton_, QStringLiteral("arke/plus"));
    createButton_->setProperty("primary", true);
    auto* existingButton = new QPushButton(QStringLiteral("Open an existing vault"), card);
    icons::withText(existingButton, QStringLiteral("arke/folder"));
    layout->addWidget(createButton_);
    existingButton->setProperty("quiet", true);
    layout->addWidget(existingButton);

    connect(browse, &QPushButton::clicked, this, [this] { selectSetupLocation(); });
    connect(createButton_, &QPushButton::clicked, this, [this] { beginCreate(); });
    connect(existingButton, &QPushButton::clicked, this, [this] { showLogin({}); });
    connect(setupConfirmation_, &QLineEdit::returnPressed, this, [this] { beginCreate(); });

    placeCard(page, card);
    return page;
}

QWidget* MainWindow::buildLoginPage() {
    auto* page = new VaultEntryPage(this);
    auto* card = cardFor(page);
    auto* layout = new QVBoxLayout(card);
    addEntryHeader(layout, QStringLiteral("Unlock your vault"),
        QStringLiteral("Enter the password for the selected vault."));

    loginLocationRow_ = new QWidget(card);
    auto* locationRow = new QHBoxLayout(loginLocationRow_);
    locationRow->setContentsMargins(0, 0, 0, 0);
    loginLocation_ = new QLineEdit(loginLocationRow_);
    loginLocation_->setPlaceholderText(QStringLiteral("Browse or paste a vault path"));
    loginLocation_->setTextMargins(10, 0, 8, 0);
    loginLocation_->setCursorPosition(0);
    auto* browse = new QPushButton(QStringLiteral("Browse…"), loginLocationRow_);
    icons::withText(browse, QStringLiteral("arke/folder"));
    locationRow->addWidget(loginLocation_, 1);
    locationRow->addWidget(browse);
    configureAuthRow(loginLocationRow_, loginLocation_, browse);
    addFieldLabel(layout, loginLocation_, QStringLiteral("Vault folder"));
    layout->addWidget(loginLocationRow_);
    loginLocation_->setClearButtonEnabled(true);
    loginLocation_->setTextMargins(0,0,0,0);
    setupLocation_->setTextMargins(0,0,0,0);
    loginLocation_->addAction(QIcon(QStringLiteral(":/arke/folder-color.png")), QLineEdit::LeadingPosition);
    setupLocation_->addAction(QIcon(QStringLiteral(":/arke/folder-color.png")), QLineEdit::LeadingPosition);

    cloudFields_ = new QWidget(card);
    auto* cloudLayout = new QVBoxLayout(cloudFields_);
    cloudLayout->setContentsMargins(0, 0, 0, 0);
    cloudLayout->setSpacing(8);
    cloudAddress_ = new QLineEdit(cloudFields_);
    cloudAddress_->setPlaceholderText(QStringLiteral("Cloud address (host:port)"));
    cloudFingerprint_ = new QLineEdit(cloudFields_);
    cloudFingerprint_->setPlaceholderText(QStringLiteral("Server public key"));
    cloudAddress_->setAccessibleName(QStringLiteral("Cloud address"));
    cloudFingerprint_->setAccessibleName(QStringLiteral("Server public key"));
    cloudLayout->addWidget(cloudAddress_);
    cloudLayout->addWidget(cloudFingerprint_);
    cloudFields_->hide();
    layout->addWidget(cloudFields_);

#ifdef Q_OS_ANDROID
    // Android has no desktop file dialogs and no user-visible filesystem;
    // the vault lives in the app-private sandbox (no storage permission
    // needed, wiped with the app). The Browse buttons become no-ops because
    // QFileDialog returns an empty path on Android.
    const QString sandbox =
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    setupLocation_->setText(QDir::toNativeSeparators(sandbox));
    loginLocation_->setText(QDir::toNativeSeparators(sandbox));
#endif

    loginPassword_ = new QLineEdit(card);
    loginPassword_->setEchoMode(QLineEdit::Password);
    loginPassword_->setObjectName(QStringLiteral("unlockPassword"));
    connect(loginLocation_, &QLineEdit::returnPressed, this, [this] { loginPassword_->setFocus(); });
    connect(setupLocation_, &QLineEdit::returnPressed, this, [this] { setupPassword_->setFocus(); });
    connect(setupPassword_, &QLineEdit::returnPressed, this, [this] { setupConfirmation_->setFocus(); });
    loginPassword_->setPlaceholderText(QStringLiteral("Enter your password"));
    addFieldLabel(layout, loginPassword_, QStringLiteral("Password"));
    layout->addWidget(loginPassword_);
    // Every auth field keeps a font-derived floor. A squeezed card must scroll
    // (placeCard puts the card in a scroll area) instead of compressing a field
    // below the height its border, padding and glyphs need.
    for (QLineEdit* field : {loginLocation_, loginPassword_, setupLocation_,
             setupPassword_, setupConfirmation_}) {
        if (field != nullptr) {
            field->setMinimumHeight(authControlHeight(field->fontMetrics()));
            field->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        }
    }

    loginError_ = errorLabel(card);
    layout->addWidget(loginError_);

    unlockButton_ = new QPushButton(QStringLiteral("Unlock vault"), card);
    icons::withText(unlockButton_, QStringLiteral("lock-open"));
    unlockButton_->setProperty("primary", true);
    auto* newVaultButton = new QPushButton(QStringLiteral("Create a new vault"), card);
    icons::withText(newVaultButton, QStringLiteral("arke/plus"));
    layout->addWidget(unlockButton_);
    newVaultButton->setProperty("quiet", true);
    layout->addWidget(newVaultButton);

    // Explicit "keep sharing" state. It has to be impossible to mistake for a
    // real lock: the vault keys are still in memory and the phone still reads
    // them, so the banner says exactly that and offers the hard lock.
    privacyBanner_ = new QWidget(card);
    auto* privacyLayout = new QVBoxLayout(privacyBanner_);
    privacyLayout->setContentsMargins(0, 0, 0, 0);
    privacyLayout->setSpacing(6);
    privacyBanner_->setObjectName(QStringLiteral("sharingWarning"));
    privacyBanner_->setAttribute(Qt::WA_StyledBackground);
    privacyBanner_->setStyleSheet(QStringLiteral(
        "QWidget#sharingWarning { background:rgba(235,152,45,25); border:1px solid rgba(235,152,45,115); border-radius:7px; }"));
    privacyLayout->setContentsMargins(10,8,10,8);
    privacyBannerText_ = new QLabel(privacyBanner_);
    privacyBannerText_->setWordWrap(true);
    privacyBannerText_->setTextFormat(Qt::PlainText);
    privacyBannerText_->setProperty("problem", true);
    privacyBannerText_->setObjectName(QStringLiteral("errorLabel"));
    privacyLockButton_ = new QPushButton(
        QStringLiteral("Lock the vault now and stop sharing"), privacyBanner_);
    icons::withText(privacyLockButton_, QStringLiteral("arke/lock"));
    privacyLockButton_->setProperty("primary", true);
    privacyLayout->addWidget(privacyBannerText_);
    privacyLayout->addWidget(privacyLockButton_);
    privacyBanner_->hide();
    // Keep active sharing and the hard lock visible even on short screens.
    layout->insertWidget(3, privacyBanner_);
    connect(privacyLockButton_, &QPushButton::clicked, this, [this] {
        privacyScreenActive_ = false;
        lockVault();
    });

    connect(browse, &QPushButton::clicked, this, [this] { selectLoginLocation(); });
    connect(unlockButton_, &QPushButton::clicked, this, [this] { beginOpen(); });
    connect(loginPassword_, &QLineEdit::returnPressed, this, [this] { beginOpen(); });

    connect(newVaultButton, &QPushButton::clicked, this, [this] { showSetup(); });

    placeCard(page, card);
    return page;
}

QWidget* MainWindow::buildUnlockedPage() {
    auto* page = new QWidget(this);
    page->installEventFilter(this);

    // Translucent command bar. Icon and list views scroll underneath it.
    libraryTop_ = new FrostedBar(FrostedBar::Band::Top, page);
    auto* toolbar = libraryTop_;
    auto* toolbarLayout = new QVBoxLayout(toolbar);
    toolbarLayout->setContentsMargins(16, 10, 12, 10);
    toolbarLayout->setSpacing(8);

    viewModeCombo_ = new QComboBox(toolbar);
    viewModeCombo_->addItem(QStringLiteral("Details"));
    viewModeCombo_->addItem(QStringLiteral("Icons"));
    viewModeCombo_->addItem(QStringLiteral("List"));
    viewModeCombo_->hide();
    tagFilterButton_ = new TagFilterButton(toolbar);
    tagFilterButton_->setMinimumWidth(150);
    searchEdit_ = new QLineEdit(toolbar);
    searchEdit_->setPlaceholderText(QStringLiteral("Search tags or names…"));
    searchEdit_->setClearButtonEnabled(true);
    searchEdit_->setMinimumWidth(220);
    const auto makeIconButton = [](QWidget* parent, const QString& icon, const QString& tip,
                                   const bool filled) {
        auto* button = new QPushButton(parent);
        if (filled) {
            button->setIcon(icons::lucideSolid(icon, QColor(0xff, 0xff, 0xff)));
        } else {
            icons::apply(button, icon, icons::Tone::Normal);
        }
        button->setIconSize(QSize(22, 22));
        button->setFixedSize(36, 36);
        button->setCursor(Qt::PointingHandCursor);
        button->setFocusPolicy(Qt::NoFocus);
        button->setToolTip(tip);
        button->setStyleSheet(filled
            ? QStringLiteral(
                "QPushButton { background: #2672c8; border: none; border-radius: 18px; padding: 0; min-height: 36px; max-height: 36px; }"
                "QPushButton:hover { background: #2168b8; }"
                "QPushButton:disabled { background: rgba(38, 114, 200, 90); }")
            : QStringLiteral(
                "QPushButton { background: transparent; border: none; border-radius: 18px; padding: 0; min-height: 36px; max-height: 36px; }"
                "QPushButton:hover { background: rgba(255, 255, 255, 28); }"
                "QPushButton:disabled { background: transparent; }"
                "QPushButton[sharing=\"true\"] { background: rgba(38, 114, 200, 90); }"));
        return button;
    };
    const auto makeIconToolButton = [](QWidget* parent, const QString& icon,
                                       const QString& tip) {
        auto* button = new QToolButton(parent);
        icons::apply(button, icon, icons::Tone::Normal);
        button->setIconSize(QSize(22, 22));
        button->setFixedSize(36, 36);
        button->setCursor(Qt::PointingHandCursor);
        button->setFocusPolicy(Qt::NoFocus);
        button->setToolTip(tip);
        button->setAccessibleName(tip);
        button->setStyleSheet(QStringLiteral(
            "QToolButton { background: transparent; border: none; border-radius: 18px; padding: 0; min-height: 36px; max-height: 36px; }"
            "QToolButton:hover { background: rgba(255, 255, 255, 28); }"
            "QToolButton:disabled { background: transparent; }"));
        return button;
    };
    // Offered only once GitHub has a newer release, the way the phone puts a
    // download icon in its library header.
    updateButton_ = makeIconToolButton(toolbar, QStringLiteral("arke/update"),
        QStringLiteral("Check for a newer version"));
    updateButton_->hide();
    importButton_ = makeIconButton(toolbar, QStringLiteral("arke/plus"),
        QStringLiteral("Add files to this vault"), false);
    // Folder import uses the same button. Both stay in step while a batch runs.
    importFolderButton_ = importButton_;
    shareButton_ = new QToolButton(toolbar);
    shareButton_->setObjectName(QStringLiteral("connectSection"));
    shareButton_->setText(QStringLiteral("Connect"));
    shareButton_->setToolTip(QStringLiteral("Connect a phone over encrypted Wi-Fi. Sharing continues when this PC locks."));
    settingsButton_ = makeIconButton(toolbar, QStringLiteral("arke/settings"),
        QStringLiteral("Settings"), false);
    settingsButton_->setObjectName(QStringLiteral("librarySettings"));
    auto* lockButton = makeIconButton(toolbar, QStringLiteral("arke/lock"),
        QStringLiteral("Lock this PC. A connected phone keeps access until you stop sharing."), false);
    lockButton->setObjectName(QStringLiteral("libraryLock"));

    auto* titleRow = new QHBoxLayout();
    titleRow->setSpacing(8);
    // The app mark sits with the page title: the window used to open on a bare
    // "Library" word with no identity, and the icon was only visible in the
    // taskbar. QLabel keeps it consistent with the caption bar's flat strip.
    auto* appMark = new QLabel(toolbar);
    appMark->setObjectName(QStringLiteral("appMark"));
    const QIcon appIcon(QStringLiteral(":/icons/app.png"));
    if (!appIcon.isNull()) {
        appMark->setPixmap(appIcon.pixmap(22, 22));
    }
    appMark->setFixedSize(22, 22);
    appMark->setScaledContents(true);
    appMark->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    appMark->setToolTip(QStringLiteral("Mega Vault Protect"));
    appMark->setAccessibleName(QStringLiteral("Mega Vault Protect"));
    titleRow->addWidget(appMark);
    auto* libraryTitle = new QLabel(QStringLiteral("Library"), toolbar);
    QFont libraryFont(QStringLiteral("Segoe UI"));
    libraryFont.setPointSize(16);
    libraryTitle->setFont(libraryFont);
    // Palette role, not a white literal: a hardcoded white title disappeared
    // against the light theme's pale command bar.
    libraryTitle->setForegroundRole(QPalette::WindowText);
    titleRow->addWidget(libraryTitle);
    titleRow->addStretch(1);
    titleRow->addWidget(importButton_);
    pluginMusicButton_ = new QToolButton(toolbar);
    pluginMusicButton_->setText(QStringLiteral("Music"));
    pluginMusicButton_->setObjectName(QStringLiteral("musicSection"));
    pluginMusicButton_->setToolTip(QStringLiteral("Your music library"));
    connect(pluginMusicButton_, &QToolButton::clicked, this, &MainWindow::openMusicLibrary);
    extensionToolsButton_ = makeIconToolButton(toolbar, QStringLiteral("arke/bolt"),
        QStringLiteral("Tools"));
    extensionToolsButton_->setObjectName(QStringLiteral("toolsSection"));
    bool toolsEnabled = false;
    for (const auto& manifest : pluginHost_->manifests())
        toolsEnabled |= manifest.protocol == "megavault-actions-v1" && pluginHost_->enabled(manifest.id);
    extensionToolsButton_->setVisible(toolsEnabled);
    connect(extensionToolsButton_, &QToolButton::clicked, this, [this] { openExtensionTools(); });
    toolbarLayout->addLayout(titleRow);

    searchEdit_->setPlaceholderText(QStringLiteral("Search names or tags"));
    searchEdit_->setToolTip(QStringLiteral("Filter the library by file name or tag"));
    searchEdit_->setMinimumWidth(160);
    auto* modeHost = new QWidget(toolbar);
    modeHost->setObjectName(QStringLiteral("viewModes"));
    modeHost->setStyleSheet(QStringLiteral(
        "QWidget#viewModes { background: rgba(255, 255, 255, 14);"
        " border: 1px solid rgba(255, 255, 255, 28); border-radius: 18px; }"));
    auto* modeLayout = new QHBoxLayout(modeHost);
    modeLayout->setContentsMargins(2, 2, 2, 2);
    modeLayout->setSpacing(0);
    auto* detailsMode = new QPushButton(modeHost);
    auto* iconsMode = new QPushButton(modeHost);
    auto* listMode = new QPushButton(modeHost);
    icons::apply(detailsMode, QStringLiteral("arke/view-columns"));
    detailsMode->setToolTip(QStringLiteral("Details"));
    icons::apply(iconsMode, QStringLiteral("arke/view-grid"));
    iconsMode->setToolTip(QStringLiteral("Icons"));
    icons::apply(listMode, QStringLiteral("arke/view-list"));
    listMode->setToolTip(QStringLiteral("List"));
    viewModeGroup_ = new QButtonGroup(toolbar);
    viewModeGroup_->setExclusive(true);
    const QString modeStyle = QStringLiteral(
        "QPushButton { min-width: 32px; max-width: 32px; min-height: 32px; max-height: 32px;"
        " padding: 0; border-radius: 16px; background: transparent; border: none; }"
        "QPushButton:checked { background: rgba(38, 114, 200, 90); }"
        "QPushButton:hover { background: rgba(255, 255, 255, 18); }"
        "QPushButton:checked:hover { background: rgba(38, 114, 200, 120); }");
    int modeId = 0;
    for (auto* button : {detailsMode, iconsMode, listMode}) {
        button->setIconSize(QSize(18, 18));
        button->setCheckable(true);
        button->setFocusPolicy(Qt::NoFocus);
        button->setCursor(Qt::PointingHandCursor);
        button->setStyleSheet(modeStyle);
        viewModeGroup_->addButton(button, modeId);
        modeLayout->addWidget(button);
        ++modeId;
    }
    sortButton_ = new QPushButton(toolbar);
    sortButton_->setFocusPolicy(Qt::NoFocus);
    sortButton_->setCursor(Qt::PointingHandCursor);
    sortButton_->setStyleSheet(QStringLiteral(
        "QPushButton { min-height: 32px; padding: 0 12px; border-radius: 16px;"
        " background: transparent; border: none; color: #2672c8; }"));
    tileSizeCombo_ = new QComboBox(toolbar);
    tileSizeCombo_->setObjectName(QStringLiteral("tileSize"));
    tileSizeCombo_->setAccessibleName(QStringLiteral("Tile size"));
    tileSizeCombo_->setToolTip(QStringLiteral("Tile size in Icon view (Ctrl + wheel over tiles)"));
    tileSizeCombo_->setFixedHeight(32);
    tileSizeCombo_->setMinimumWidth(84);
    tileSizeCombo_->setMaximumWidth(108);
    tileSizeCombo_->addItem(QStringLiteral("Default"), 0);
    tileSizeCombo_->addItem(QStringLiteral("Small"), 112);
    tileSizeCombo_->addItem(QStringLiteral("Medium"), 156);
    tileSizeCombo_->addItem(QStringLiteral("Large"), 220);
    tileSizeCombo_->addItem(QStringLiteral("Extra large"), 300);
    const int savedTile = QSettings().value(QStringLiteral("gallery/tileSize"), 0).toInt();
    const int tileIndex = tileSizeCombo_->findData(savedTile);
    tileSizeCombo_->setCurrentIndex(tileIndex < 0 ? 0 : tileIndex);
    tileSizeCombo_->hide();
    auto* filterRow = new QHBoxLayout();
    filterRow->setSpacing(8);
    filterRow->addWidget(searchEdit_, 1);
    filterRow->addWidget(sortButton_);
    filterRow->addWidget(modeHost);
    filterRow->addWidget(tileSizeCombo_);
    filterRow->addWidget(tagFilterButton_);
    toolbarLayout->addLayout(filterRow);

    crumbHost_ = new QWidget(toolbar);
    crumbHost_->setStyleSheet(QStringLiteral("background: transparent;"));
    // The bar's height is computed from this row's size hint (layoutLibraryChrome). A
    // rebuild empties the row while it recreates the crumbs, and a hint measured in that
    // window came back degenerate: the bar was then resized below its children's minimums
    // and the path bar was clipped. The floor keeps the row's contribution stable.
    crumbHost_->setMinimumHeight(40);
    crumbLayout_ = new QHBoxLayout(crumbHost_);
    crumbLayout_->setContentsMargins(0, 0, 0, 0);
    crumbLayout_->setSpacing(2);
    toolbarLayout->addWidget(crumbHost_);
    rebuildBreadcrumb();

    // Explorer-style gallery views fill the window.
    auto* galleryTree = new GalleryTree(page);
    galleryTree->onDragStart = [this] { captureDragPayload(true); };
    detailsTree_ = galleryTree;
    detailsTree_->setObjectName(QStringLiteral("gallery"));
    detailsTree_->setColumnCount(7);
    detailsTree_->setItemDelegateForColumn(5, new TagMarkerDelegate(detailsTree_));
    detailsTree_->setHeaderLabels({
        QStringLiteral("Name"), QStringLiteral("Size"), QStringLiteral("Duration"),
        QStringLiteral("Resolution"), QStringLiteral("Codec"), QStringLiteral("Tags"),
        QStringLiteral("Imported")});
    detailsTree_->setRootIsDecorated(false);
    detailsTree_->setAlternatingRowColors(true);
    detailsTree_->setUniformRowHeights(true);
    detailsTree_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    detailsTree_->setAcceptDrops(true);
    detailsTree_->viewport()->setAcceptDrops(true);
    detailsTree_->setDragEnabled(true);
    detailsTree_->setDragDropMode(QAbstractItemView::DragDrop);
    detailsTree_->setDefaultDropAction(Qt::TargetMoveAction);
    detailsTree_->viewport()->installEventFilter(this);
    detailsTree_->installEventFilter(this);
    detailsTree_->header()->setStretchLastSection(true);
    detailsTree_->setSortingEnabled(false);
    detailsTree_->header()->setSectionsClickable(true);
    detailsTree_->header()->setSortIndicatorShown(true);
    detailsTree_->header()->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(detailsTree_->header(), &QHeaderView::sectionClicked, this, [this](const int section) {
        if (section >= 0 && section <= 6) {
            applyGallerySort(section);
        }
    });
    connect(detailsTree_->header(), &QWidget::customContextMenuRequested, this,
        [this](const QPoint& position) {
            showGalleryColumnsMenu(detailsTree_->header()->mapToGlobal(position));
        });
    iconList_ = new IconGrid(page);
    static_cast<IconGrid*>(iconList_)->onDragStart = [this] { captureDragPayload(false); };
    static_cast<IconGrid*>(iconList_)->onTileZoom = [this](int step) {
        if (tileSizeCombo_ == nullptr) {
            return;
        }
        const int index = std::clamp(tileSizeCombo_->currentIndex() + step, 0,
            tileSizeCombo_->count() - 1);
        if (index != tileSizeCombo_->currentIndex()) {
            tileSizeCombo_->setCurrentIndex(index);
        }
    };
    iconList_->setObjectName(QStringLiteral("gallery"));
    iconList_->setItemDelegate(new InstagramDelegate(iconList_));
    // The provider folder's Download buttons are widgets over rows: keep them on
    // their rows when the list scrolls.
    connect(iconList_->verticalScrollBar(), &QScrollBar::valueChanged, this,
        [this] { syncPluginRowButtons(); });
    iconList_->setViewMode(QListView::IconMode);
    iconList_->setSpacing(0);
    iconList_->setWordWrap(false);
    iconList_->setResizeMode(QListView::Adjust);
    iconList_->setMovement(QListView::Static);
    iconList_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    iconList_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    iconList_->setAcceptDrops(true);
    iconList_->viewport()->setAcceptDrops(true);
    iconList_->setDragEnabled(true);
    iconList_->setDragDropMode(QAbstractItemView::DragDrop);
    iconList_->setDefaultDropAction(Qt::TargetMoveAction);
    iconList_->viewport()->installEventFilter(this);
    iconList_->installEventFilter(this);
    connect(iconList_->verticalScrollBar(), &QAbstractSlider::valueChanged, this, [this](int) {
        decorateVisible();
    });
    connect(detailsTree_->verticalScrollBar(), &QAbstractSlider::valueChanged, this, [this](int) {
        decorateVisible();
    });

    galleryStack_ = new QStackedWidget(page);
    galleryStack_->addWidget(detailsTree_);
    galleryStack_->addWidget(iconList_);
    networkBrowser_ = new NetworkBrowser(page);
    connect(networkBrowser_, &NetworkBrowser::listingChanged, this, &MainWindow::renderNetworkGallery);
    connect(networkBrowser_, &NetworkBrowser::statusChanged, this, &MainWindow::showStatus);
    connect(networkBrowser_, &NetworkBrowser::connected, this, [this] {
        updateShareSpace(activeNetworkId_, networkBrowser_->usedBytes(), networkBrowser_->availableBytes());
        if (activeNetworkId_.isEmpty() || networkRememberSaved_) return;
        for (const auto& location : loadNetworkLocations()) {
            if (location.id != activeNetworkId_) continue;
            if (location.remember) {
                QString error;
                if (!rememberNetworkCredential(location, cloudState_->accountPassword, &error)
                    && !error.isEmpty()) {
                    showNotice(error);
                }
            }
            networkRememberSaved_ = true;
            break;
        }
    });
    connect(networkBrowser_, &NetworkBrowser::vaultsAvailable, this,
            [this](const QMap<QString, QString>& names) {
        if (!networkMode_ || !vault_ || !vault_->is_unlocked()) return;
        const auto location = networkBrowser_->location();
        const bool owner = networkBrowser_->canManage();
        const auto sealedKeys = networkBrowser_->property("encryptedKeys").toStringList();
        cloudState_->showingVaults = true;
        auto& server = cloudState_->servers[location.id];
        server.location = location;
        server.names = names;
        server.firstVault=networkBrowser_->property("firstVault").toBool();
        server.encrypted = QSet<QString>(sealedKeys.begin(), sealedKeys.end());
        server.owner = owner;
        for (const auto& key : server.sessions.keys()) {
            if (!names.contains(key)) revokeVaultSession(location, server.sessions.take(key));
        }
        updateVaultList(location.id);
        renderNetworkGallery();
    });
    connect(networkBrowser_, &NetworkBrowser::signInRequested, this, [this] {
        if (!cloudState_->vaultKey.isEmpty()) {
            const auto location = networkBrowser_->location();
            const auto key = cloudState_->vaultKey;
            if (cloudState_->servers[location.id].sessions.value(key) != activeNetworkPassword_) return;
            cloudState_->servers[location.id].sessions.remove(key);
            updateVaultList(location.id);
            leaveNetworkMode();
            openNetworkLocation(location);
            return;
        }
        if (activeNetworkId_.isEmpty()) return;
        NetworkLocation location;
        bool found = false;
        for (const auto& entry : loadNetworkLocations()) {
            if (entry.id == activeNetworkId_) {
                location = entry;
                found = true;
                break;
            }
        }
        if (!found) return;
        QString password;
        if (!promptNetworkSignIn(location, &password)) return;
        cloudState_->accountPassword = password;
        activeNetworkPassword_ = password;
        networkRememberSaved_ = false;
        if (location.protocol == QStringLiteral("smb")) {
            QString error;
            if (!connectSmb(location, password, &error)) {
                showNotice(error);
                return;
            }
        }
        networkBrowser_->setLocation(location, password, activeNetworkPath_);
        renderNetworkGallery();
    });
    // The footer follows the selection: four selected files report their own
    // combined size instead of the whole folder's.
    connect(iconList_, &QListWidget::itemSelectionChanged, this, [this] {
        updateSelectionFooter();
    });
    connect(detailsTree_, &QTreeWidget::itemSelectionChanged, this, [this] {
        updateSelectionFooter();
    });

    // Explorer-style folder pane. It sits beside both gallery views and is laid
    // out by layoutLibraryChrome, because the library page uses floating bars
    // instead of a layout. Its width collapses to a thin strip.
    auto* pane = new FrostedBar(FrostedBar::Band::Sidebar, page);
    pane->setRefreshInterval(180);
    folderPane_ = pane;
    folderPane_->setObjectName(QStringLiteral("folderPane"));
    // Plain QWidget needs this for the stylesheet background and divider to paint.
    folderPane_->setAttribute(Qt::WA_StyledBackground, true);
    // Palette roles: the pane and its tree have to read correctly in both themes.
    folderPane_->setStyleSheet(QStringLiteral(
        "QWidget#folderPane { background: palette(window);"
        " border-right: 1px solid palette(midlight); }"
        "QTreeWidget#folderTree { background: transparent; border: none; color: palette(text); }"
        "QTreeWidget#folderTree::item { min-height: 26px; border-radius: 6px; }"
        "QTreeWidget#folderTree::item:hover { background: palette(alternate-base); }"
        "QTreeWidget#folderTree::item:selected { background: palette(highlight);"
        " color: palette(highlighted-text); }"
        "QLabel#folderPaneTitle { color: palette(mid); font-size: 9pt;"
        " font-weight: 600; background: transparent; }"
        "QPushButton#folderPaneToggle { background: transparent; border: none; padding: 0; }"
        "QPushButton#folderPaneToggle:hover { background: palette(alternate-base);"
        " border-radius: 6px; }"));
    auto* paneLayout = new QVBoxLayout(folderPane_);
    paneLayout->setContentsMargins(6, 6, 6, 6);
    paneLayout->setSpacing(4);
    networkPanel_ = new NetworkPanel(folderPane_);
    paneLayout->insertWidget(0, networkPanel_);
    connect(networkPanel_, &NetworkPanel::locationsChanged, this, [this] {
        galleryCache_->space.clear();
        clearCloudSessions();
        if (!vault_ || !vault_->is_unlocked()) return;
        if (networkMode_) {
            for (const auto& saved : loadNetworkLocations()) {
                if (saved.id == activeNetworkId_) {
                    openNetworkLocation(saved, activeNetworkPath_, false);
                    return;
                }
            }
            openFolder(0);
        } else if (currentFolderId_ == 0) refreshGallery();
    });
    connect(networkPanel_, &NetworkPanel::locationChosen, this,
        [this](const NetworkLocation& location) { openNetworkLocation(location); });
    connect(networkPanel_, &NetworkPanel::vaultChosen, this,
        [this](const QString& id, const QString& key) { openCloudVault(id, key); });
    connect(networkPanel_, &NetworkPanel::createVaultRequested, this, [this](const NetworkLocation& server) {
        if (!vault_ || !vault_->is_unlocked() || !cloudState_->servers.value(server.id).owner) return;
        auto location=server;
        QString account;
        if (!lookupNetworkPassword(server,&account) && !promptNetworkSignIn(location,&account)) return;
        const auto generation=cloudState_->unlockGeneration;
        InWindowSheet sheet(this);
        sheet.setTitle(tr("New vault"));
        sheet.setMessage(tr("Choose a unique password of at least 12 characters. Save it somewhere safe. The server cannot reset it."));
        auto* name=sheet.addTextEntry(QLineEdit::Normal,{},tr("Vault name"));
        auto* first=sheet.addTextEntry(QLineEdit::Password,{},tr("Vault password"));
        auto* repeat=sheet.addTextEntry(QLineEdit::Password,{},tr("Confirm password"));
        sheet.addButton(tr("Cancel"),0,false);
        sheet.addButton(tr("Create vault"),1,true);
        for (auto* field : {name, first}) {
            disconnect(field,&QLineEdit::returnPressed,&sheet,nullptr);
            auto* next=field==name ? first : repeat;
            connect(field,&QLineEdit::returnPressed,next,[next]{next->setFocus();});
        }
        QTimer::singleShot(0,name,[name]{name->setFocus();});
        if (sheet.run()!=1 || generation!=cloudState_->unlockGeneration) return;
        const auto label=name->text().trimmed();
        if (label.isEmpty() || label.size()>80 || first->text().size()<12 || first->text()==account
            || first->text()!=repeat->text()) {
            showNotice(tr("Enter a vault name and matching passwords of at least 12 characters. Use a different password from your server account."));
            return;
        }
        const auto password=first->text().toUtf8();
        first->clear();
        repeat->clear();
        auto* watcher=new QFutureWatcher<RemoteListing>(this);
        showStatus(tr("Creating %1…").arg(label),false);
        connect(watcher,&QFutureWatcherBase::finished,this,[this,watcher,location,generation,label] {
            const auto result=watcher->result();
            watcher->deleteLater();
            if (generation!=cloudState_->unlockGeneration || !vault_ || !vault_->is_unlocked()
                || !cloudState_->servers.contains(location.id)) {
                revokeVaultSession(location,result.vaultSession);
                return;
            }
            showStatus({},false);
            if (result.vaultNames.isEmpty()) {
                showNotice(result.error);
                return;
            }
            const auto key=result.vaultNames.firstKey();
            auto& server=cloudState_->servers[location.id];
            server.location=location;
            server.names.insert(key,label);
            server.firstVault=false;
            server.encrypted.insert(key);
            if (!result.vaultSession.isEmpty()) server.sessions.insert(key,result.vaultSession);
            updateVaultList(location.id);
            if (result.vaultSession.isEmpty()) {
                showNotice(tr("Vault created. Reopen it to finish setup. %1").arg(result.error));
                return;
            }
            openCloudVault(location.id,key);
        });
        const bool isFirst=cloudState_->servers.value(location.id).firstVault;
        watcher->setFuture(QtConcurrent::run([location,account,label,password,isFirst] {
            return createNativeCloud(location,account,label,password,isFirst);
        }));
    });
    connect(networkPanel_, &NetworkPanel::lockRequested, this, &MainWindow::lockCloudVault);
    auto* paneHeader = new QHBoxLayout();
    paneHeader->setContentsMargins(6, 0, 0, 0);
    paneHeader->setSpacing(2);
    folderPaneLabel_ = new QLabel(QStringLiteral("Folders"), folderPane_);
    folderPaneLabel_->setObjectName(QStringLiteral("folderPaneTitle"));
    folderPaneToggle_ = new QPushButton(folderPane_);
    folderPaneToggle_->setIconSize(QSize(14, 14));
    folderPaneToggle_->setObjectName(QStringLiteral("folderPaneToggle"));
    folderPaneToggle_->setAccessibleName(QStringLiteral("Collapse the folder pane"));
    folderPaneToggle_->setToolTip(QStringLiteral("Collapse the folder pane"));
    folderPaneToggle_->setFixedSize(22, 22);
    folderPaneToggle_->setIcon(icons::lucide(QStringLiteral("chevron-left")));
    folderPaneToggle_->setFocusPolicy(Qt::NoFocus);
    folderPaneToggle_->setCursor(Qt::PointingHandCursor);
    paneHeader->addWidget(folderPaneLabel_, 1);
    paneHeader->addWidget(folderPaneToggle_, 0, Qt::AlignRight);
    folderTree_ = new FolderTreeWidget(folderPane_);
    folderTree_->setObjectName(QStringLiteral("folderTree"));
    folderTree_->setDragEnabled(true);
    folderTree_->setDragDropMode(QAbstractItemView::DragDrop);
    folderTree_->setHeaderHidden(true);
    folderTree_->setRootIsDecorated(true);
    folderTree_->setIndentation(14);
    folderTree_->setUniformRowHeights(true);
    folderTree_->setSelectionMode(QAbstractItemView::SingleSelection);
    folderTree_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    folderTree_->setAcceptDrops(true);
    folderTree_->viewport()->setAcceptDrops(true);
    folderTree_->installEventFilter(this);
    folderTree_->viewport()->installEventFilter(this);
    paneLayout->addLayout(paneHeader);
    paneLayout->addWidget(folderTree_, 1);
    folderPane_->hide();
    connect(folderPaneToggle_, &QPushButton::clicked, this, [this] {
        setFolderPaneCollapsed(!folderPaneCollapsed_);
    });
    connect(folderTree_, &QTreeWidget::itemClicked, this,
        [this](QTreeWidgetItem* item, int) {
            if (item == nullptr) {
                return;
            }
            if (QApplication::keyboardModifiers().testFlag(Qt::ControlModifier)) return;
            const auto id = item->data(0, Qt::UserRole).toLongLong();
            if (networkMode_ || id != currentFolderId_) {
                openFolder(id);
            }
        });
    // The set of open folders is replayed onto the rebuilt tree after a refresh.
    connect(folderTree_, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* item) {
        if (item != nullptr) {
            expandedFolders_.insert(item->data(0, Qt::UserRole).toLongLong());
        }
    });
    connect(folderTree_, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem* item) {
        if (item != nullptr) {
            expandedFolders_.erase(item->data(0, Qt::UserRole).toLongLong());
        }
    });
    // Hovering a closed folder mid-drag opens it, the way Explorer does.
    dragExpandTimer_ = new QTimer(this);
    dragExpandTimer_->setSingleShot(true);
    connect(dragExpandTimer_, &QTimer::timeout, this, [this] {
        const std::int64_t id = dragExpandFolder_;
        dragExpandFolder_ = 0;
        if (id == 0 || folderTree_ == nullptr) {
            return;
        }
        std::function<QTreeWidgetItem*(QTreeWidgetItem*)> findItem =
            [&findItem, id](QTreeWidgetItem* node) -> QTreeWidgetItem* {
            for (int index = 0; index < node->childCount(); ++index) {
                auto* child = node->child(index);
                if (child->data(0, Qt::UserRole).toLongLong() == id) {
                    return child;
                }
                if (auto* hit = findItem(child)) {
                    return hit;
                }
            }
            return nullptr;
        };
        if (auto* item = findItem(folderTree_->invisibleRootItem())) {
            expandedFolders_.insert(id);
            item->setExpanded(true);
        }
    });

    libraryBottom_ = new FrostedBar(FrostedBar::Band::Bottom, page);
    auto* statusBar = libraryBottom_;
    auto* statusLayout = new QHBoxLayout(statusBar);
    statusLayout->setContentsMargins(12, 4, 12, 4);
    statusLayout->setSpacing(12);
    unlockedLocation_ = new QLabel(statusBar);
    unlockedLocation_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    unlockedLocation_->setStyleSheet(QStringLiteral("color: rgba(255, 255, 255, 180);"));
    statusCountLabel_ = new QLabel(statusBar);
    statusCountLabel_->setStyleSheet(QStringLiteral("color: rgba(255, 255, 255, 180);"));
    transfersButton_ = new QPushButton(QStringLiteral("Transfers"), statusBar);
    icons::withText(transfersButton_, QStringLiteral("arke/refresh"));
    transfersButton_->setFlat(true);
    transfersButton_->setCursor(Qt::PointingHandCursor);
    transfersButton_->setStyleSheet(QStringLiteral(
        "QPushButton { color: #2672c8; background: transparent; font-weight: 600; }"
        "QPushButton:hover { color: #5aa6f0; }"));
    transfersButton_->hide();
    connect(transfersButton_, &QPushButton::clicked, this, [this] { showTransfers(); });
    progressBar_ = new QProgressBar(statusBar);
    progressBar_->setFixedWidth(160);
    progressBar_->setFixedHeight(8);
    progressBar_->setTextVisible(false);
    progressBar_->hide();
    galleryStatus_ = new QLabel(statusBar);
    galleryStatus_->setObjectName(QStringLiteral("statusNote"));
    galleryStatus_->hide();
    emptyState_ = new QLabel(page);
    emptyState_->setAlignment(Qt::AlignCenter);
    emptyState_->setWordWrap(true);
    emptyState_->setAttribute(Qt::WA_TransparentForMouseEvents);
    emptyState_->setStyleSheet(QStringLiteral(
        "color: #aeaeb2; font: 14px \"Segoe UI\"; background: transparent;"));
    emptyState_->hide();
    statusLayout->addWidget(unlockedLocation_);
    statusLayout->addStretch(1);
    statusLayout->addWidget(transfersButton_);
    statusLayout->addWidget(progressBar_);
    statusLayout->addWidget(statusCountLabel_);
    statusLayout->addWidget(galleryStatus_);

    connect(lockButton, &QPushButton::clicked, this, [this] { lockVault(); });
    connect(updateButton_, &QToolButton::clicked, this, [this] { beginUpdateInstall(); });
    connect(importButton_, &QPushButton::clicked, this, [this] {
        if (networkMode_) {
            networkMenu(importButton_);
            return;
        }
        CommandPopup menu(this);
        icons::apply(menu.addCommand(QStringLiteral("Import files…"), 1), QStringLiteral("arke/open"));
        icons::apply(menu.addCommand(QStringLiteral("Import folder…"), 2), QStringLiteral("arke/folder"));
        icons::apply(menu.addCommand(QStringLiteral("New note"), 3), QStringLiteral("arke/rename"));
        icons::apply(menu.addCommand(QStringLiteral("New record"), 4), QStringLiteral("arke/copy"));
        icons::apply(menu.addCommand(QStringLiteral("New from template…"), 5), QStringLiteral("arke/bolt"));
        icons::apply(menu.addCommand(QStringLiteral("New folder"), 6), QStringLiteral("arke/folder-plus"));
        icons::apply(menu.addCommand(QStringLiteral("Import package…"), 7), QStringLiteral("arke/update"));
        icons::apply(menu.addCommand(QStringLiteral("Export package…"), 8), QStringLiteral("arke/external"));
        const QPoint origin = importButton_->mapToGlobal(QPoint(0, importButton_->height()));
        if (menu.empty()) { return; }
        placePopup(&menu, origin);
        switch (menu.exec()) {
        case 1:
            beginImport();
            break;
        case 2:
            beginImportFolder();
            break;
        case 3:
            beginNewNote();
            break;
        case 4:
            beginNewRecord();
            break;
        case 5:
            beginNewRecordFromTemplate();
            break;
        case 6:
            beginNewFolder();
            break;
        case 7:
            beginImportPackage();
            break;
        case 8:
            beginExportPackage(0);
            break;
        default:
            break;
        }
    });
    connect(shareButton_, &QToolButton::clicked, this, [this] { openShare(); });
    connect(settingsButton_, &QPushButton::clicked, this, [this] { openSettings(); });
    connect(viewModeCombo_, qOverload<int>(&QComboBox::currentIndexChanged),
        this, [this](const int index) { setViewMode(index); });
    connect(viewModeGroup_, QOverload<int>::of(&QButtonGroup::buttonClicked),
        this, [this](const int index) {
            if (viewModeCombo_->currentIndex() != index) {
                viewModeCombo_->setCurrentIndex(index);
            }
        });
    connect(sortButton_, &QPushButton::clicked, this, [this] {
        QMenu menu(this);
        menu.setWindowFlags(Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
        menu.setAttribute(Qt::WA_TranslucentBackground);
        const QStringList labels{
            QStringLiteral("Name"), QStringLiteral("Size"), QStringLiteral("Duration"),
            QStringLiteral("Resolution"), QStringLiteral("Codec"), QStringLiteral("Tags"),
            QStringLiteral("Imported")};
        for (int i = 0; i < labels.size(); ++i) {
            QString text = labels.at(i);
            if (i == sortKey_) {
                text += sortAscending_ ? QStringLiteral("  ↑") : QStringLiteral("  ↓");
            }
            QAction* action = menu.addAction(text);
            action->setData(i);
        }
        QAction* chosen = menu.exec(sortButton_->mapToGlobal(QPoint(0, sortButton_->height())));
        if (chosen != nullptr) {
            applyGallerySort(chosen->data().toInt());
        }
    });
    connect(tagFilterButton_, &TagFilterButton::selectionChanged,
        this, [this](const QStringList& tags) {
            tagFilterNames_ = tags;
            // Coalesce rapid checkmark changes just like gallery text search.
            searchTimer_->start();
        });
    connect(tagFilterButton_, &TagFilterButton::addTagRequested,
        this, [this](const QString& name) {
            if (!vault_ || !vault_->is_unlocked()) {
                return;
            }
            const auto created = vault_->create_tag(name.toStdString());
            if (!created) {
                showStatus(QString::fromUtf8(
                    core::user_message(created.error().code).data()), true);
                return;
            }
            refreshTagFilter();
        });
    connect(searchEdit_, &QLineEdit::textChanged, this, [this](const QString& text) {
        searchText_ = text.trimmed();
        if (networkMode_) renderNetworkGallery();
        else searchTimer_->start();
    });
    connect(detailsTree_, &QTreeWidget::itemDoubleClicked,
        this, [this](QTreeWidgetItem* item, int) {
            const int kind = item->data(0, Qt::UserRole + 12).toInt();
            const auto id = item->data(0, Qt::UserRole).toLongLong();
                        if (pluginFolder_) {
                handlePluginRow(kind, item->data(0, Qt::UserRole + 21).toInt());
                return;
            }
            if (kind == 1) {
                openFolder(-id);
            } else if (kind == 2) {
                openFolder(id);
            } else if (kind == kKindPhone) {
                openPeerBrowser();
            } else if (kind == kKindNetwork) {
                openNetworkById(item->data(0, kNetworkIdRole).toString());
            } else if (kind == kKindRemoteFolder || kind == kKindRemoteFile) {
                activateRemoteEntry(item->data(0, kRemotePathRole).toString(), kind == kKindRemoteFolder);
            } else if (kind == kKindPluginSearch) {
                enterPluginFolder(searchText_);
            } else {
                beginPlayback(id);
            }
        });
    connect(iconList_, &QListWidget::itemDoubleClicked,
        this, [this](QListWidgetItem* item) {
            const int kind = item->data(Qt::UserRole + 12).toInt();
            const auto id = item->data(Qt::UserRole).toLongLong();
                        if (pluginFolder_) {
                handlePluginRow(kind, item->data(Qt::UserRole + 21).toInt());
                return;
            }
            if (kind == 1) {
                openFolder(-id);
            } else if (kind == 2) {
                openFolder(id);
            } else if (kind == kKindPhone) {
                openPeerBrowser();
            } else if (kind == kKindNetwork) {
                openNetworkById(item->data(kNetworkIdRole).toString());
            } else if (kind == kKindRemoteFolder || kind == kKindRemoteFile) {
                activateRemoteEntry(item->data(kRemotePathRole).toString(), kind == kKindRemoteFolder);
            } else if (kind == kKindPluginSearch) {
                enterPluginFolder(searchText_);
            } else {
                beginPlayback(id);
            }
        });
    detailsTree_->setContextMenuPolicy(Qt::CustomContextMenu);
    iconList_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(detailsTree_, &QWidget::customContextMenuRequested, this,
        [this](const QPoint& position) {
            showGalleryContextMenu(detailsTree_->viewport()->mapToGlobal(position));
        });
    connect(iconList_, &QWidget::customContextMenuRequested, this,
        [this](const QPoint& position) {
            showGalleryContextMenu(iconList_->viewport()->mapToGlobal(position));
        });

    QSettings settings;
    sortKey_ = settings.value(QStringLiteral("gallery/sortKey"), 0).toInt();
    sortAscending_ = settings.value(QStringLiteral("gallery/sortAscending"), true).toBool();
    if (sortKey_ < 0 || sortKey_ > 6) {
        sortKey_ = 0;
    }
    hiddenGalleryColumns_ = settings.value(QStringLiteral("gallery/hiddenColumns"), 0).toInt() & 0x7e;
    applyGalleryColumnPreferences();
    connect(tileSizeCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
        if (tileSizeCombo_ == nullptr) {
            return;
        }
        QSettings().setValue(QStringLiteral("gallery/tileSize"), tileSizeCombo_->currentData().toInt());
        if (iconList_ == nullptr || iconList_->viewMode() != QListView::IconMode) {
            return;
        }
        layoutInstagramGrid(iconList_);
        iconList_->doItemsLayout();
        iconList_->viewport()->update();
        decorateVisible();
    });
    galleryPreview_ = new GalleryPreview(detailsTree_, iconList_, galleryStack_, page);
    galleryPreview_->onShown = [this] { scheduleCloudPreview(); };
    connect(detailsTree_, &QTreeWidget::itemSelectionChanged, this, &MainWindow::scheduleCloudPreview);
    connect(iconList_, &QListWidget::itemSelectionChanged, this, &MainWindow::scheduleCloudPreview);
    explorer_ = new LibraryExplorer(*this, page, galleryPreview_, QIcon(folderPixmap()), libraryTitle, modeHost, appMark, lockButton);
    rebuildBreadcrumb();
    updateSortButton();
    const int saved_view = settings.value(QStringLiteral("gallery/viewMode"), explorer_->isEnabled() ? 0 : 1).toInt();
    viewModeCombo_->setCurrentIndex(saved_view);
    setViewMode(saved_view);
    layoutLibraryChrome();
    return page;
}

void MainWindow::layoutLibraryChrome() {
    QWidget* page = galleryStack_ != nullptr ? galleryStack_->parentWidget() : nullptr;
    if (page == nullptr || libraryTop_ == nullptr || libraryBottom_ == nullptr) {
        return;
    }
    // The bar's height is computed from a size *hint*, and a hint taken while one of its rows is
    // momentarily empty comes back short. Qt then clips every row in the bar rather than laying it
    // out smaller, so the title, the search field and the path collapse together, and the bar stays
    // that way until some later pass happens to re-lay it out -- which is why a second drag can put
    // it back. A drag rewrites the crumbs' stylesheets on every move, a rebuild empties the crumb
    // row, and either can catch the hint in that window.
    //
    // So the barrier is removed from the hint: the bar is never allowed below what its own layout
    // requires, measured after activating it. Rows that are hidden do not count, so the bar still
    // shrinks when a row legitimately goes away.
    int required = 0;
    if (auto* layout = libraryTop_->layout()) {
        layout->activate();
        required = layout->sizeHint().height();
        libraryTop_->setMinimumHeight(required);
    }
    const int topHeight = std::max({required, libraryTop_->sizeHint().height(), 44});
    const int bottomHeight = std::max(libraryBottom_->sizeHint().height(), 28);
    const bool details = galleryStack_->currentWidget() == detailsTree_;
    const bool paneVisible = folderPane_ != nullptr && folderPane_->isVisibleTo(page);
    const bool sidebar = explorer_ && explorer_->isEnabled();
    const int paneWidth = paneVisible ? (sidebar ? (folderPaneCollapsed_ ? 48 : 224)
                                                  : (folderPaneCollapsed_ ? 34 : 208)) : 0;
    if (networkPanel_ != nullptr) {
        networkPanel_->setVisible(paneVisible && !folderPaneCollapsed_
            && vault_ && vault_->is_unlocked());
    }
    const int rightWidth = explorer_ ? explorer_->arrange(paneWidth, topHeight, bottomHeight) : 0;
    const int galleryWidth = std::max(0, page->width() - paneWidth - rightWidth);
    if (paneVisible) {
        const int paneInset = sidebar ? 0 : (folderPaneCollapsed_ ? 4 : 8);
        const int start = sidebar && explorerCaption_ ? explorerCaption_->height() : topHeight;
        folderPane_->setGeometry(paneInset, start, std::max(0, paneWidth - paneInset),
            std::max(0, page->height() - start - bottomHeight));
    }
    if (details) {
        libraryTop_->setGeometry(0, 0, page->width(), topHeight);
        libraryBottom_->setGeometry(0, std::max(0, page->height() - bottomHeight), page->width(), bottomHeight);
        galleryStack_->setGeometry(
            paneWidth, topHeight, galleryWidth, std::max(0, page->height() - topHeight - bottomHeight));
    } else {
        galleryStack_->setGeometry(paneWidth, 0, galleryWidth, page->height());
        libraryTop_->setGeometry(0, 0, page->width(), topHeight);
        libraryBottom_->setGeometry(0, std::max(0, page->height() - bottomHeight), page->width(), bottomHeight);
        galleryStack_->lower();
    }
    libraryTop_->raise();
    if (sidebar && paneVisible) folderPane_->raise();
    libraryBottom_->raise();
    if (emptyState_ != nullptr && emptyState_->isVisible() && galleryStack_ != nullptr) {
        const QRect area = galleryStack_->geometry();
        emptyState_->setGeometry(area.adjusted(64, 36, -64, -36));
        emptyState_->raise();
    }
    // Keep the first and last rows fully visible. The bars float over the
    // gallery, so without this inset the top icons sit halfway underneath.
    if (iconList_ != nullptr) {
        static_cast<IconGrid*>(iconList_)->setChromeInset(
            details ? 0 : topHeight, details ? 0 : bottomHeight);
    }
    auto* area = qobject_cast<QAbstractScrollArea*>(galleryStack_->currentWidget());
    static_cast<FrostedBar*>(folderPane_)->follow(sidebar && paneVisible ? area : nullptr);
    libraryTop_->follow(area);
    libraryBottom_->follow(area);
    // Row buttons sit over rows, so they follow every layout change.
    syncPluginRowButtons();
}

void MainWindow::setViewMode(const int index) {
    if (tileSizeCombo_ != nullptr) {
        tileSizeCombo_->setVisible(index == 1);
    }
    switch (index) {
    case 0: // Details
        galleryStack_->setCurrentWidget(detailsTree_);
        break;
    case 1: // Icons: three square columns, picture only.
        iconList_->setViewMode(QListView::IconMode);
        iconList_->setSpacing(0);
        iconList_->setWordWrap(false);
        galleryStack_->setCurrentWidget(iconList_);
        layoutInstagramGrid(iconList_);
        break;
    default: // List
        iconList_->setViewMode(QListView::ListMode);
        iconList_->setIconSize(QSize(44, 44));
        iconList_->setGridSize(QSize());
        iconList_->setSpacing(0);
        iconList_->setUniformItemSizes(true);
        galleryStack_->setCurrentWidget(iconList_);
        break;
    }
    if (index == 1) {
        iconList_->setUniformItemSizes(false);
    }
    if (sortButton_ != nullptr) {
        sortButton_->setVisible(index != 0 || (explorer_ && explorer_->isEnabled()));
    }
    if (viewModeGroup_ != nullptr) {
        if (QAbstractButton* button = viewModeGroup_->button(index)) {
            button->setChecked(true);
        }
    }
    // Large-icon cards carry a name + tags caption; rebuild the captions so
    // they match the mode that was just selected.
    for (int i = 0; i < iconList_->count(); ++i) {
        updateIconItemText(iconList_->item(i));
    }
    // Relayout from the top so icons never start half-clipped after a mode
    // switch (Qt IconMode keeps the old scroll offset and item layout).
    iconList_->scrollToTop();
    iconList_->doItemsLayout();
    layoutLibraryChrome();
    decorateVisible();
    if (isVisible() && galleryStack_ != nullptr) {
        fadeInWidget(galleryStack_->currentWidget());
    }
    QSettings settings;
    settings.setValue(QStringLiteral("gallery/viewMode"), index);
}

void MainWindow::applyGalleryColumnPreferences() {
    if (detailsTree_ == nullptr) {
        return;
    }
    detailsTree_->showColumn(0);
    for (int column = 1; column <= 6; ++column) {
        detailsTree_->setColumnHidden(column, (hiddenGalleryColumns_ & (1 << column)) != 0);
    }
}

void MainWindow::showGalleryColumnsMenu(const QPoint& global_position) {
    if (detailsTree_ == nullptr) {
        return;
    }
    static const QStringList labels{
        QStringLiteral("Name"), QStringLiteral("Size"), QStringLiteral("Duration"),
        QStringLiteral("Resolution"), QStringLiteral("Codec"), QStringLiteral("Tags"),
        QStringLiteral("Imported")};
    QMenu menu(this);
    menu.setObjectName(QStringLiteral("columnsMenu"));
    for (int column = 0; column < labels.size(); ++column) {
        QAction* action = menu.addAction(labels.at(column));
        action->setCheckable(true);
        action->setData(column);
        action->setEnabled(column != 0);
        action->setChecked(column == 0
            || (hiddenGalleryColumns_ & (1 << column)) == 0);
    }
    menu.addSeparator();
    QAction* showAll = menu.addAction(QStringLiteral("Show all columns"));
    QAction* chosen = menu.exec(global_position);
    if (chosen == nullptr) {
        return;
    }
    if (chosen == showAll) {
        hiddenGalleryColumns_ = 0;
    } else {
        const int column = chosen->data().toInt();
        if (column >= 1 && column <= 6) {
            hiddenGalleryColumns_ ^= (1 << column);
        }
    }
    hiddenGalleryColumns_ &= 0x7e;
    QSettings().setValue(QStringLiteral("gallery/hiddenColumns"), hiddenGalleryColumns_);
    applyGalleryColumnPreferences();
    if (explorer_ != nullptr && explorer_->isEnabled()) {
        explorer_->refreshColumns();
    } else {
        layoutLibraryChrome();
    }
}

void MainWindow::updateSortButton() {
    if (sortButton_ == nullptr) {
        return;
    }
    const QStringList labels{
        QStringLiteral("Name"), QStringLiteral("Size"), QStringLiteral("Duration"),
        QStringLiteral("Resolution"), QStringLiteral("Codec"), QStringLiteral("Tags"),
        QStringLiteral("Imported")};
    const int key = std::clamp(sortKey_, 0, labels.size() - 1);
    if (explorer_ && explorer_->isEnabled()) {
        sortButton_->setText({});
        sortButton_->setToolTip(QStringLiteral("Sort by %1 (%2)").arg(labels.at(key),
            sortAscending_ ? QStringLiteral("ascending") : QStringLiteral("descending")));
        return;
    }
    sortButton_->setToolTip(QStringLiteral("Sort files"));
    sortButton_->setText(QStringLiteral("%1  %2")
        .arg(sortAscending_ ? QStringLiteral("↑") : QStringLiteral("↓"), labels.at(key)));
}

void MainWindow::applyGallerySort(const int key) {
    if (sortKey_ == key) {
        sortAscending_ = !sortAscending_;
    } else {
        sortKey_ = key;
        sortAscending_ = true;
    }
    QSettings settings;
    settings.setValue(QStringLiteral("gallery/sortKey"), sortKey_);
    settings.setValue(QStringLiteral("gallery/sortAscending"), sortAscending_);
    updateSortButton();
    sortGalleryItems();
}

void MainWindow::showGallerySortIndicator() {
    if (detailsTree_ == nullptr) {
        return;
    }
    auto* header = detailsTree_->header();
    header->setSectionsClickable(true);
    header->setSortIndicatorShown(true);
    const int column = std::clamp(sortKey_, 0, std::max(0, detailsTree_->columnCount() - 1));
    header->blockSignals(true);
    header->setSortIndicator(column, sortAscending_ ? Qt::AscendingOrder : Qt::DescendingOrder);
    header->blockSignals(false);
}

void MainWindow::scheduleGallerySort() {
    if (gallerySortQueued_) {
        return;
    }
    gallerySortQueued_ = true;
    QTimer::singleShot(400, this, [this] {
        gallerySortQueued_ = false;
        sortGalleryItems();
    });
}

void MainWindow::sortGalleryItems() {
    if (iconList_ == nullptr || detailsTree_ == nullptr) {
        return;
    }
    if (sortingGallery_) {
        gallerySortAgain_ = true;
        return;
    }
    sortingGallery_ = true;
    const bool iconUpdates = iconList_->updatesEnabled();
    const bool treeUpdates = detailsTree_->updatesEnabled();
    iconList_->setUpdatesEnabled(false);
    detailsTree_->setUpdatesEnabled(false);
    detailsTree_->setSortingEnabled(false);

    {
        QSignalBlocker blockList(iconList_);
        QSignalBlocker blockListSelection(iconList_->selectionModel());
        QSignalBlocker blockTree(detailsTree_);
        QSignalBlocker blockTreeSelection(detailsTree_->selectionModel());

        const auto selected = iconList_->selectedItems();
        const auto* previous = iconList_->currentItem();
        QList<QListWidgetItem*> items;
        items.reserve(iconList_->count());
        for (int i = 0; i < iconList_->count(); ++i) {
            items.append(iconList_->item(i));
        }

        const int key = sortKey_;
        const bool ascending = sortAscending_;
        std::stable_sort(items.begin(), items.end(), [key, ascending](QListWidgetItem* left, QListWidgetItem* right) {
            if (left == nullptr || right == nullptr) {
                return left == nullptr && right != nullptr;
            }
            auto rank = [](QListWidgetItem* item) {
                const int kind = item->data(Qt::UserRole + 12).toInt();
                if (kind == 2 || kind == kKindPhone || kind == kKindNetwork) {
                    return 0;
                }
                return kind == 1 || kind == kKindRemoteFolder ? 1 : 2;
            };
            const int leftRank = rank(left);
            const int rightRank = rank(right);
            if (leftRank != rightRank) {
                return leftRank < rightRank;
            }
            auto textCompare = [](const QString& a, const QString& b) {
                return a.compare(b, Qt::CaseInsensitive);
            };
            auto numberCompare = [](const qlonglong a, const qlonglong b) {
                return a < b ? -1 : (a > b ? 1 : 0);
            };
            int compared = 0;
            // Duration, resolution, and codec fill in as probes finish. A zero
            // or blank value is "not known yet" and stays after known rows, in
            // both directions, so rows do not leap through the list.
            bool placedUnknown = false;
            switch (key) {
            case 1:
                compared = numberCompare(
                    left->data(Qt::UserRole + 6).toLongLong(),
                    right->data(Qt::UserRole + 6).toLongLong());
                break;
            case 2: {
                const qlonglong ld = left->data(Qt::UserRole + 7).toLongLong();
                const qlonglong rd = right->data(Qt::UserRole + 7).toLongLong();
                if (ld <= 0 || rd <= 0) {
                    compared = (ld <= 0 && rd <= 0) ? 0 : (ld <= 0 ? 1 : -1);
                    placedUnknown = true;
                } else {
                    compared = numberCompare(ld, rd);
                }
                break;
            }
            case 3: {
                const qlonglong lp = left->data(Qt::UserRole + 8).toLongLong();
                const qlonglong rp = right->data(Qt::UserRole + 8).toLongLong();
                if (lp <= 0 || rp <= 0) {
                    compared = (lp <= 0 && rp <= 0) ? 0 : (lp <= 0 ? 1 : -1);
                    placedUnknown = true;
                } else {
                    compared = numberCompare(lp, rp);
                }
                break;
            }
            case 4: {
                const QString lc = left->data(Qt::UserRole + 11).toString();
                const QString rc = right->data(Qt::UserRole + 11).toString();
                if (lc.isEmpty() || rc.isEmpty()) {
                    compared = (lc.isEmpty() && rc.isEmpty()) ? 0 : (lc.isEmpty() ? 1 : -1);
                    placedUnknown = true;
                } else {
                    compared = textCompare(lc, rc);
                }
                break;
            }
            case 5:
                compared = textCompare(
                    left->data(Qt::UserRole + 2).toString(),
                    right->data(Qt::UserRole + 2).toString());
                break;
            case 6:
                compared = numberCompare(
                    left->data(Qt::UserRole + 9).toLongLong(),
                    right->data(Qt::UserRole + 9).toLongLong());
                break;
            default:
                compared = textCompare(
                    left->data(Qt::UserRole + 1).toString(),
                    right->data(Qt::UserRole + 1).toString());
                break;
            }
            if (compared == 0) {
                compared = numberCompare(
                    left->data(Qt::UserRole).toLongLong(),
                    right->data(Qt::UserRole).toLongLong());
            } else if (placedUnknown) {
                return compared < 0;
            }
            if (!ascending) {
                compared = -compared;
            }
            return compared < 0;
        });

        bool orderChanged = false;
        for (int i = 0; i < items.size(); ++i) {
            if (iconList_->item(i) != items.at(i)) {
                orderChanged = true;
                break;
            }
        }
        if (orderChanged) {
            iconList_->setCurrentItem(nullptr);
            detailsTree_->setCurrentItem(nullptr);
            while (iconList_->count() > 0) {
                iconList_->takeItem(iconList_->count() - 1);
            }

        struct RowKey {
            int kind{0};
            qlonglong id{0};
            QString remote;
            bool operator==(const RowKey& other) const {
                return kind == other.kind && id == other.id && remote == other.remote;
            }
        };
        struct RowKeyHash {
            std::size_t operator()(const RowKey& key) const {
                return std::hash<qlonglong>{}(key.id) ^ (static_cast<std::size_t>(key.kind) << 1) ^ qHash(key.remote);
            }
        };
        std::unordered_map<RowKey, QTreeWidgetItem*, RowKeyHash> treeById;
        QList<QTreeWidgetItem*> treeExtras;
        treeById.reserve(static_cast<std::size_t>(std::max(0, detailsTree_->topLevelItemCount())));
        while (detailsTree_->topLevelItemCount() > 0) {
            auto* treeItem = detailsTree_->takeTopLevelItem(detailsTree_->topLevelItemCount() - 1);
            if (treeItem == nullptr) {
                continue;
            }
            const RowKey row{
                treeItem->data(0, Qt::UserRole + 12).toInt(),
                treeItem->data(0, Qt::UserRole).toLongLong(),
                treeItem->data(0, kNetworkIdRole).toString() + treeItem->data(0, kRemotePathRole).toString()};
            const auto inserted = treeById.emplace(row, treeItem);
            if (!inserted.second) {
                treeExtras.append(treeItem);
            }
        }

        QListWidgetItem* currentItem = nullptr;
        QTreeWidgetItem* currentTree = nullptr;
        for (auto* item : items) {
            if (item == nullptr) {
                continue;
            }
            iconList_->addItem(item);
            const qlonglong id = item->data(Qt::UserRole).toLongLong();
            QTreeWidgetItem* treeItem = nullptr;
            const auto found = treeById.find(RowKey{item->data(Qt::UserRole + 12).toInt(), id,
                item->data(kNetworkIdRole).toString() + item->data(kRemotePathRole).toString()});
            if (found != treeById.end()) {
                treeItem = found->second;
                treeById.erase(found);
                detailsTree_->addTopLevelItem(treeItem);
            }
            if (selected.contains(item)) {
                item->setSelected(true);
                if (treeItem != nullptr) {
                    treeItem->setSelected(true);
                }
            }
            if (item == previous) {
                currentItem = item;
                currentTree = treeItem;
            }
        }
        for (auto& entry : treeById) {
            detailsTree_->addTopLevelItem(entry.second);
        }
        for (auto* extra : treeExtras) {
            detailsTree_->addTopLevelItem(extra);
        }
        if (currentItem != nullptr) {
            iconList_->setCurrentItem(currentItem);
        }
        if (currentTree != nullptr) {
            detailsTree_->setCurrentItem(currentTree);
        }
        }
    }

    iconList_->setUpdatesEnabled(iconUpdates);
    detailsTree_->setUpdatesEnabled(treeUpdates);
    showGallerySortIndicator();
    sortingGallery_ = false;
    if (gallerySortAgain_) {
        gallerySortAgain_ = false;
        sortGalleryItems();
    }
}

void MainWindow::refreshTagFilter() {
    if (!vault_ || !vault_->is_unlocked()) {
        return;
    }
    const auto generation = ++tagGeneration_;
    const auto vault = vault_;
    auto* watcher =
        new QFutureWatcher<std::shared_ptr<core::Result<std::vector<core::TagInfo>>>>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, generation, vault, watcher] {
        const auto outcome = *watcher->result();
        watcher->deleteLater();
        if (generation != tagGeneration_ || vault_ != vault) {
            return;
        }
        // A transient read failure must not silently discard the selection.
        if (!outcome) return;
        QVector<TagFilterOption> options;
        options.reserve(static_cast<int>(outcome.value().size()));
        for (const auto& tag : outcome.value()) {
            options.push_back({QString::fromStdString(tag.name),
                static_cast<quint64>(tag.video_count)});
        }
        tagFilterButton_->setTags(options);
    });
    watcher->setFuture(QtConcurrent::run([vault] {
        return std::make_shared<core::Result<std::vector<core::TagInfo>>>(
            vault->list_tags());
    }));
}

void MainWindow::beginEditTags(const std::vector<std::int64_t>& video_ids) {
    if (!vault_ || !vault_->is_unlocked() || video_ids.empty()) {
        return;
    }
    const auto vault = vault_;
    if (tagEditorWatcher_ != nullptr) {
        tagEditorWatcher_->waitForFinished();
    }
    tagEditorWatcher_ = new QFutureWatcher<std::shared_ptr<TagEditorData>>(this);
    connect(tagEditorWatcher_, &QFutureWatcherBase::finished, this,
        [this] { finishEditTags(); });
    tagEditorWatcher_->setFuture(QtConcurrent::run([vault, video_ids] {
        auto data = std::make_shared<TagEditorData>();
        data->video_ids = video_ids;
        auto all = vault->list_tags();
        if (all) {
            data->all_tags = all.value();
        }
        // A tag starts checked only when EVERY selected video carries it, so
        // the dialog applies one exact tag set to all of them: checking adds
        // the tag to every video, unchecking removes it from every video.
        // Tags held by only some videos are left alone unless the user
        // explicitly checks or unchecks them.
        QSet<QString> shared;
        std::vector<core::TagInfo> first_video_tags;
        bool first = true;
        for (const auto id : video_ids) {
            auto own = vault->tags_for_video(id);
            if (!own) {
                continue;
            }
            QSet<QString> names;
            for (const auto& tag : own.value()) {
                names.insert(QString::fromStdString(tag.name));
            }
            if (first) {
                shared = names;
                first_video_tags = own.value();
                first = false;
            } else {
                shared.intersect(names);
            }
        }
        for (const auto& tag : first_video_tags) {
            if (shared.contains(QString::fromStdString(tag.name))) {
                data->video_tags.push_back(tag);
            }
        }
        return data;
    }));
}

void MainWindow::finishEditTags() {
    auto* completed = tagEditorWatcher_;
    tagEditorWatcher_ = nullptr;
    const auto data = completed->result();
    completed->deleteLater();
    if (!data || !vault_) {
        return;
    }

    InWindowSheet dialog(this);
    dialog.setTitle(QStringLiteral("Edit tags"));
    auto* layout = dialog.body();

    if (data->video_ids.size() > 1U) {
        auto* hint = new QLabel(
            QStringLiteral("Applying to %1 selected items — checked tags are set on all of them.")
                .arg(data->video_ids.size()));
        hint->setWordWrap(true);
        layout->addWidget(hint);
    }

    auto* list = new QListWidget(&dialog);
    QSet<QString> applied;
    for (const auto& tag : data->video_tags) {
        applied.insert(QString::fromStdString(tag.name));
    }
    for (const auto& tag : data->all_tags) {
        auto* item = new QListWidgetItem(QString::fromStdString(tag.name), list);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(
            applied.contains(QString::fromStdString(tag.name))
                ? Qt::Checked : Qt::Unchecked);
    }

    auto* inputRow = new QHBoxLayout();
    auto* input = new QLineEdit();
    input->setPlaceholderText(QStringLiteral("New tag…"));
    auto* addButton = new QPushButton(QStringLiteral("Add"));
    icons::withText(addButton, QStringLiteral("plus"));
    inputRow->addWidget(input, 1);
    inputRow->addWidget(addButton);

    list->setMinimumHeight(220);
    layout->addWidget(list, 1);
    layout->addLayout(inputRow);
    dialog.addButton(QStringLiteral("Cancel"), 0, false, QStringLiteral("x"));
    dialog.addButton(QStringLiteral("Save"), 1, true, QStringLiteral("check"));

    connect(addButton, &QPushButton::clicked, &dialog, [list, input] {
        const QString name = input->text().trimmed();
        if (name.isEmpty()) {
            return;
        }
        for (int i = 0; i < list->count(); ++i) {
            if (list->item(i)->text().compare(name, Qt::CaseInsensitive) == 0) {
                list->item(i)->setCheckState(Qt::Checked);
                list->setCurrentRow(i);
                input->clear();
                return;
            }
        }
        auto* item = new QListWidgetItem(name, list);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(Qt::Checked);
        list->setCurrentItem(item);
        input->clear();
    });
    if (dialog.run() != 1) {
        return;
    }

    QSet<QString> desired;
    for (int i = 0; i < list->count(); ++i) {
        if (list->item(i)->checkState() == Qt::Checked) {
            desired.insert(list->item(i)->text());
        }
    }
    if (desired == applied) {
        return; // nothing changed
    }

    const auto vault = vault_;
    const auto video_ids = data->video_ids;
    importButton_->setEnabled(false);
    importFolderButton_->setEnabled(false);
    settingsButton_->setEnabled(false);
    adminWatcher_ = new QFutureWatcher<std::shared_ptr<core::Result<bool>>>(this);
    connect(adminWatcher_, &QFutureWatcherBase::finished, this, [this] {
        auto* completed = adminWatcher_;
        adminWatcher_ = nullptr;
        const auto outcome = *completed->result();
        completed->deleteLater();
        importButton_->setEnabled(true);
        importFolderButton_->setEnabled(true);
        settingsButton_->setEnabled(true);
        if (!outcome) {
            setError(galleryStatus_,
                QString::fromUtf8(core::user_message(outcome.error().code).data()));
            galleryStatus_->setVisible(true);
            return;
        }
        refreshTagFilter();
        refreshGallery();
    });
    adminWatcher_->setFuture(QtConcurrent::run([vault, video_ids, applied, desired] {
        for (const auto& name : desired) {
            if (!applied.contains(name)) {
                for (const auto id : video_ids) {
                    (void)vault->add_tag(id, name.toUtf8().constData());
                }
            }
        }
        auto tags = vault->list_tags();
        if (tags) {
            for (const auto& tag : tags.value()) {
                const QString name = QString::fromStdString(tag.name);
                if (applied.contains(name) && !desired.contains(name)) {
                    for (const auto id : video_ids) {
                        (void)vault->remove_tag(id, tag.id);
                    }
                }
            }
        }
        return std::make_shared<core::Result<bool>>(true);
    }));
}

namespace {
// Keep the gallery's compact action strip on the same popup surface and
// dismissal path as the other command menus.
class GalleryMenu final {
public:
    explicit GalleryMenu(QWidget* parent) : popup_(parent) {
        rows_ = static_cast<QVBoxLayout*>(popup_.layout());
        // The popup layout uses SetFixedSize; size the layout itself so Qt
        // does not clamp a short command list back to the longest label.
        rows_->addStrut(232);
        rows_->setContentsMargins(8, 8, 8, 8);
        popup_.setStyleSheet(QStringLiteral(R"(
            QDialog#commandPopup { background: transparent; border: none; }
            QPushButton#menuCommand, QPushButton#menuDanger, QToolButton {
                color: palette(text); background: transparent; border: none;
                border-radius: 6px; font-size: 10pt;
            }
            QPushButton#menuCommand, QPushButton#menuDanger {
                min-height: 32px; text-align: left; padding: 0 8px;
            }
            QToolButton { font-size: 9pt; padding: 4px; min-height: 44px; }
            QPushButton#menuCommand:hover, QPushButton#menuCommand:focus,
            QToolButton:hover, QToolButton:focus { background: rgba(130, 134, 142, 35); }
            QPushButton#menuDanger, QToolButton#menuDanger { color: #ff6b6b; }
            QPushButton#menuDanger:hover, QToolButton#menuDanger:hover,
            QPushButton#menuDanger:focus, QToolButton#menuDanger:focus {
                background: rgba(255, 69, 58, 36);
            }
        )"));
    }

    void quick(const QString& text, int result, const QString& icon, const QString& shortcut,
               bool danger = false) {
        if (!strip_) {
            strip_ = new QHBoxLayout;
            strip_->setSpacing(2);
            rows_->addLayout(strip_);
        }
        auto* button = new QToolButton(&popup_);
        button->setText(text);
        button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        strip_->addWidget(button, 1);
        configure(button, result, icon, shortcut, danger);
    }

    void row(const QString& text, int result, const QString& icon,
             const QString& shortcut = {}, bool danger = false) {
        auto* button = new QPushButton(text, &popup_);
        button->setAutoDefault(false);
        configure(button, result, icon, shortcut, danger);
        if (!shortcut.isEmpty()) {
            auto* hint = new QLabel(shortcut, button);
            hint->setAttribute(Qt::WA_TransparentForMouseEvents);
            hint->setStyleSheet(QStringLiteral("background: transparent; color: palette(mid); font-size: 9pt;"));
            auto* layout = new QHBoxLayout(button);
            layout->setContentsMargins(0, 0, 10, 0);
            layout->addStretch();
            layout->addWidget(hint);
            button->setMinimumWidth(button->sizeHint().width() + hint->sizeHint().width() + 16);
        }
        rows_->addWidget(button);
    }

    void divider() {
        auto* line = new QWidget(&popup_);
        line->setFixedHeight(1);
        line->setAttribute(Qt::WA_StyledBackground);
        line->setStyleSheet(QStringLiteral("background: rgba(128, 128, 128, 45);"));
        rows_->addSpacing(2);
        rows_->addWidget(line);
        rows_->addSpacing(2);
    }

    int execAt(const QPoint& position) {
        placePopup(&popup_, position);
        return popup_.exec();
    }

private:
    void configure(QAbstractButton* button, int result, const QString& icon,
                   const QString& shortcut, bool danger) {
        button->setObjectName(danger ? QStringLiteral("menuDanger") : QStringLiteral("menuCommand"));
        button->setCursor(Qt::PointingHandCursor);
        button->setFocusPolicy(Qt::StrongFocus);
        button->setIconSize(QSize(16, 16));
        icons::apply(button, icon);
        if (!shortcut.isEmpty()) {
            button->setShortcut(QKeySequence(shortcut));
            button->setToolTip(QStringLiteral("%1 (%2)").arg(button->text(), shortcut));
        }
        QObject::connect(button, &QAbstractButton::clicked, &popup_, [this, result] { popup_.done(result); });
    }

    CommandPopup popup_;
    QVBoxLayout* rows_;
    QHBoxLayout* strip_ = nullptr;
};
} // namespace

void MainWindow::showGalleryContextMenu(const QPoint& global_position) {
    qlonglong role = -1;
    QString networkId, remotePath;
    int kind = 0;
    bool on_item = false;
    if (galleryStack_->currentWidget() == detailsTree_) {
        auto* item = detailsTree_->itemAt(
            detailsTree_->viewport()->mapFromGlobal(global_position));
        if (item != nullptr) {
            on_item = true;
            networkId = item->data(0, kNetworkIdRole).toString();
            remotePath = item->data(0, kRemotePathRole).toString();
            role = item->data(0, Qt::UserRole).toLongLong();
            kind = item->data(0, Qt::UserRole + 12).toInt();
            if (!item->isSelected()) {
                detailsTree_->setCurrentItem(item, 0,
                    QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
            }
        }
    } else {
        auto* item = iconList_->itemAt(
            iconList_->viewport()->mapFromGlobal(global_position));
        if (item != nullptr) {
            on_item = true;
            networkId = item->data(kNetworkIdRole).toString();
            remotePath = item->data(kRemotePathRole).toString();
            role = item->data(Qt::UserRole).toLongLong();
            kind = item->data(Qt::UserRole + 12).toInt();
            if (!item->isSelected()) {
                iconList_->setCurrentItem(item, QItemSelectionModel::ClearAndSelect);
            }
        }
    }

    GalleryMenu menu(this);
    // Provider rows are not vault items: rename/move/delete would act on a
    // synthetic id. Their own rows carry open and download instead.
    if (pluginFolder_ && (kind == kKindPluginBack || kind == kKindPluginAlbum
            || kind == kKindPluginEntry)) {
        return;
    }
    if (networkMode_ && cloudState_->showingVaults) {
        if (on_item && kind == kKindNetwork) {
            menu.row(tr("Open vault"), 1, QStringLiteral("folder-open"));
            if (menu.execAt(global_position) == 1) openNetworkById(networkId);
        }
        return;
    }
    if (networkMode_) {
        const auto generation = galleryGeneration_;
        const bool folder = kind == kKindRemoteFolder;
        const bool file = kind == kKindRemoteFile;
        if (folder || file) {
            menu.quick(tr("Copy"), 9, QStringLiteral("arke/copy"), tr("Ctrl+C"));
            menu.quick(tr("Cut"), 18, QStringLiteral("arke/cut"), tr("Ctrl+X"));
            menu.quick(tr("Rename"), 19, QStringLiteral("arke/rename"), tr("F2"));
        }
        if (!galleryCache_->copiedLocal.isEmpty() || !galleryCache_->copiedRemote.isEmpty()
            || !cutItems_.empty())
            menu.quick(folder ? tr("Paste into folder") : tr("Paste"), 10, QStringLiteral("arke/paste"), tr("Ctrl+V"));
        if ((folder || file) && networkBrowser_->canDelete())
            menu.quick(tr("Delete"), 11, QStringLiteral("arke/trash"), tr("Del"), true);
        if (networkBrowser_->canManage())
            menu.row(tr("Vault manager and Trash…"), 12, QStringLiteral("arke/settings"));
        if (file) {
            menu.row(tr("Preview"), 13, QStringLiteral("arke/preview"));
            menu.row(tr("Open in Mega Vault"), 14, QStringLiteral("arke/open"));
            menu.row(tr("Open with system app"), 15, QStringLiteral("arke/external"));
        }
        if (!on_item) {
            menu.row(tr("New note"), 16, QStringLiteral("arke/rename"));
            menu.row(tr("New record"), 17, QStringLiteral("arke/copy"));
        }
        if (folder) menu.row(tr("Open"), 1, QStringLiteral("arke/open"), tr("Enter"));
        if (!networkBrowser_->entries().isEmpty()) {
            menu.row(on_item ? tr("Import to vault…") : tr("Import folder contents…"),
                2, QStringLiteral("folder-plus"));
        }
        if (folder || file) menu.row(tr("Download to…"), 5, QStringLiteral("download"));
        if (file) menu.row(tr("Save as…"), 3, QStringLiteral("arke/open"));
        menu.row(tr("Upload files…"), 6, QStringLiteral("arke/arrow-up"));
        menu.row(tr("Upload folder…"), 7, QStringLiteral("arke/folder"));
        menu.row(tr("New folder…"), 8, QStringLiteral("arke/folder-plus"));
        if (!on_item) menu.row(tr("Refresh"), 4, QStringLiteral("refresh-cw"), QStringLiteral("F5"));
        const int choice = menu.execAt(global_position);
        if (generation != galleryGeneration_ || !networkMode_) return;
        if (choice >= 13 && choice <= 15) {
            for (const auto& entry : networkBrowser_->entries()) {
                if (entry.path != remotePath) continue;
                if (choice == 15) beginCloudSystemOpen(entry);
                else {
                    if (choice == 13 && explorer_ && !galleryPreview_->isVisible()) explorer_->showPreview();
                    prepareCloudFile(entry, choice == 14);
                }
                break;
            }
            return;
        }
        if (choice == 16) { beginNewNote(); return; }
        if (choice == 17) { beginNewRecord(); return; }
        if (choice == 1) activateRemoteEntry(remotePath, folder);
        if (choice == 2) beginNetworkImport();
        if (choice == 3) {
            for (const auto& entry : networkBrowser_->entries()) {
                if (entry.path != remotePath) continue;
                beginCloudSaveAs(entry);
                break;
            }
        }
        if (choice == 19) {
            for (const auto& entry : networkBrowser_->entries()) {
                if (entry.path != remotePath) continue;
                beginCloudRename(entry);
                break;
            }
        }
        if (choice == 18) cutSelection();
        if (choice == 4) refreshGallery();
        if (choice == 11) networkTransfer(11, {remotePath});
        else if (choice == 9) copySelection(0, remotePath);
        else if (choice == 10) pasteCopy(0, folder ? remotePath : activeNetworkPath_);
        else if (choice >= 5) networkTransfer(choice);
        return;
    }
    if (on_item && kind == kKindNetwork) {
        for (const auto& location : loadNetworkLocations()) {
            if (location.id != networkId) continue;
            menu.row(tr("Open"), 1, QStringLiteral("folder-open"), tr("Enter"));
            menu.divider();
            menu.row(tr("Edit network location…"), 2, QStringLiteral("pencil"));
            menu.row(tr("Remove network location…"), 3, QStringLiteral("trash"), {}, true);
            switch (menu.execAt(global_position)) {
            case 1: openNetworkById(networkId); break;
            case 2: networkPanel_->editLocation(location); break;
            case 3: networkPanel_->removeLocation(location); break;
            }
            break;
        }
        return;
    }
    if (on_item && kind == kKindPhone) {
        menu.row(QStringLiteral("Open"), 1, QStringLiteral("smartphone"), QStringLiteral("Enter"));
        menu.divider();
        menu.row(QStringLiteral("Disconnect phone"), 2, QStringLiteral("unplug"), {}, true);
        switch (menu.execAt(global_position)) {
        case 1:
            openPeerBrowser();
            break;
        case 2:
            if (shareServer_) {
                shareServer_->unlinkPeer();
            }
            break;
        default:
            break;
        }
        return;
    }
    const bool detailsView = galleryStack_ != nullptr
        && galleryStack_->currentWidget() == detailsTree_;
    const auto addColumnsCommand = [&] {
        if (detailsView) {
            menu.divider();
            menu.row(QStringLiteral("Edit columns…"), 20, QStringLiteral("arke/view-columns"));
        }
    };
    if (!on_item || kind == 2) {
        menu.row(QStringLiteral("New folder"), 1, QStringLiteral("arke/folder-plus"));
        menu.row(QStringLiteral("New note"), 2, QStringLiteral("square-pen"));
        menu.row(QStringLiteral("New record"), 3, QStringLiteral("arke/plus"));
        menu.row(QStringLiteral("New from template…"), 4, QStringLiteral("arke/copy"));
        menu.divider();
        menu.row(QStringLiteral("Import package…"), 5, QStringLiteral("download"));
        if (!cutItems_.empty() || !galleryCache_->copiedRemote.isEmpty()) {
            menu.row(QStringLiteral("Paste"), 6, QStringLiteral("arke/paste"), QStringLiteral("Ctrl+V"));
        }
        addColumnsCommand();
        switch (menu.execAt(global_position)) {
        case 1:
            beginNewFolder();
            break;
        case 2:
            beginNewNote();
            break;
        case 3:
            beginNewRecord();
            break;
        case 4:
            beginNewRecordFromTemplate();
            break;
        case 5:
            beginImportPackage();
            break;
        case 6:
            pasteCutSelection();
            break;
        case 20:
            showGalleryColumnsMenu(global_position);
            break;
        default:
            break;
        }
        return;
    }
    if (kind == 1) {
        const qlonglong folder_id = -role;
        menu.quick(tr("Copy"), 21, QStringLiteral("arke/copy"), tr("Ctrl+C"));
        menu.quick(QStringLiteral("Cut"), 6, QStringLiteral("arke/cut"), QStringLiteral("Ctrl+X"));
        if (!cutItems_.empty() || !galleryCache_->copiedRemote.isEmpty()) {
            menu.quick(QStringLiteral("Paste"), 7, QStringLiteral("arke/paste"), QStringLiteral("Ctrl+V"));
        }
        menu.quick(QStringLiteral("Rename"), 2, QStringLiteral("arke/rename"), QStringLiteral("F2"));
        menu.quick(QStringLiteral("Remove"), 4, QStringLiteral("arke/trash"), QStringLiteral("Del"), true);
        menu.divider();
        menu.row(QStringLiteral("Open"), 1, QStringLiteral("arke/open"), QStringLiteral("Enter"));
        menu.row(QStringLiteral("Move to…"), 3, QStringLiteral("arke/folder"));
        menu.divider();
        menu.row(QStringLiteral("Export as package…"), 5, QStringLiteral("arke/external"));
        addColumnsCommand();
        switch (menu.execAt(global_position)) {
        case 1:
            openFolder(folder_id);
            break;
        case 2:
            beginRenameFolder(folder_id);
            break;
        case 21:
            copySelection(role);
            break;
        case 6:
            cutSelection();
            break;
        case 7: {
            if (!galleryCache_->copiedRemote.isEmpty()) {
                pasteCopy(folder_id);
                break;
            }
            // Paste into the folder that was right-clicked, as Explorer does.
            const auto rows = cutItems_;
            if (moveRowsToFolder(rows, folder_id, cutFolderId_)) {
                clearCut();
            }
            break;
        }
        case 3:
            beginMoveSelection(folder_id);
            break;
        case 4:
            beginRemoveFolder(folder_id);
            break;
        case 5:
            beginExportPackage(folder_id);
            break;
        case 20:
            showGalleryColumnsMenu(global_position);
            break;
        default:
            break;
        }
        return;
    }

    const std::int64_t video_id = role;
    const int count = std::max(1, static_cast<int>(selectedVideoIds().size()));
    const QString countText = count > 1
        ? QStringLiteral(" %1 items").arg(count)
        : QString();

    menu.quick(tr("Copy"), 21, QStringLiteral("arke/copy"), tr("Ctrl+C"));
    menu.quick(QStringLiteral("Cut"), 8, QStringLiteral("arke/cut"), QStringLiteral("Ctrl+X"));
    if (!cutItems_.empty() || !galleryCache_->copiedRemote.isEmpty()) {
        menu.quick(QStringLiteral("Paste"), 9, QStringLiteral("arke/paste"), QStringLiteral("Ctrl+V"));
    }
    if (count == 1) {
        menu.quick(QStringLiteral("Rename"), 3, QStringLiteral("arke/rename"), QStringLiteral("F2"));
    }
    menu.quick(QStringLiteral("Remove") + countText, 6, QStringLiteral("arke/trash"), QStringLiteral("Del"), true);
    menu.divider();
    menu.row(QStringLiteral("Open"), 1, QStringLiteral("arke/open"), QStringLiteral("Enter"));
    menu.row(count > 1 ? QStringLiteral("Edit tags") : QStringLiteral("Edit tags…"),
             2, QStringLiteral("arke/tag"));
    menu.divider();
    menu.row(count > 1 ? QStringLiteral("Move") + countText + QStringLiteral("…")
                       : QStringLiteral("Move to…"), 4, QStringLiteral("arke/folder"));
    menu.row(count > 1 ? QStringLiteral("Restore") + countText
                       : QStringLiteral("Restore to folder…"), 5, QStringLiteral("arke/undo"));
    menu.divider();
    menu.row(QStringLiteral("Export as package…"), 7, QStringLiteral("arke/external"));
    addColumnsCommand();
    switch (menu.execAt(global_position)) {
    case 1:
        beginPlayback(video_id);
        break;
    case 2: {
        auto ids = selectedVideoIds();
        if (ids.empty()) {
            ids.push_back(video_id);
        }
        beginEditTags(ids);
        break;
    }
    case 3:
        beginRenameVideo(video_id);
        break;
    case 4:
        beginMoveSelection(0);
        break;
    case 21:
        copySelection(role);
        break;
    case 8:
        cutSelection();
        break;
    case 9:
        pasteCutSelection();
        break;
    case 5:
        beginRestoreSelected();
        break;
    case 7:
        beginExportPackage(0);
        break;
    case 6:
        beginRemoveSelected();
        break;
    case 20:
        showGalleryColumnsMenu(global_position);
        break;
    default:
        break;
    }
}

void MainWindow::selectSetupLocation() {
    QFileDialog::Options options = QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks;
    QString start = setupLocation_->text();
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    // Keep the picker available when the desktop portal or GTK dialog fails to open.
    options |= QFileDialog::DontUseNativeDialog;
    if (!QDir(start).exists() || start.isEmpty()) {
        start = QDir::homePath();
    }
#endif
    const QString selected = WindowFilePicker::getExistingDirectory(
        this, QStringLiteral("Choose vault storage location"), start, options);
    if (!selected.isEmpty()) {
        setupLocation_->setText(QDir::toNativeSeparators(selected));
    }
}

void MainWindow::selectLoginLocation() {
    const QString selected = WindowFilePicker::getExistingDirectory(
        this, QStringLiteral("Choose existing vault"), loginLocation_->text(),
        QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
    if (!selected.isEmpty()) {
        loginLocation_->setText(QDir::toNativeSeparators(selected));
    }
}

void MainWindow::beginCreate() {
    setError(setupError_, {});
    const auto root = pathFromText(setupLocation_->text());
    if (root.empty()) {
        setupLocation_->setFocus();
        setError(setupError_, QStringLiteral("Choose a vault storage location."));
        return;
    }
    if (setupPassword_->text().isEmpty()) {
        setupPassword_->setFocus();
        setError(setupError_, QStringLiteral("Enter a password."));
        return;
    }
    if (setupPassword_->text() != setupConfirmation_->text()) {
        setupConfirmation_->setFocus();
        setupConfirmation_->selectAll();
        setError(setupError_, QStringLiteral("The password confirmation does not match."));
        return;
    }
    // The field is emptied here, before Argon2id runs, and the bytes live in a
    // locked buffer that wipes itself when the worker drops it.
    setupConfirmation_->clear();
    auto password = std::make_shared<core::Secret>();
    if (auto captured = takeSecretFromLineEdit(setupPassword_)) {
        *password = std::move(*captured);
    } else {
        setError(setupError_, QStringLiteral(
            "This password could not be held in protected memory. Try a shorter one."));
        return;
    }
    const auto parameters = selectedParameters(securityProfile_->currentIndex());
    setBusy(true);
    watcher_ = new QFutureWatcher<std::shared_ptr<VaultOperationResult>>(this);
    connect(watcher_, &QFutureWatcherBase::finished, this, [this] { finishOperation(); });
    watcher_->setFuture(QtConcurrent::run([root, password, parameters] {
        auto outcome = std::make_shared<VaultOperationResult>();
        auto result = core::Vault::create(root, *password, parameters);
        if (result) {
            outcome->keys = deriveSyncKeys(root, *password);
            outcome->succeeded = true;
            outcome->vault = std::make_unique<core::Vault>(std::move(result.value()));
        } else {
            outcome->error = result.error();
        }
        password->wipe();
        return outcome;
    }));
}

void MainWindow::beginCloudLogin() {
    loginPassword_->clear();
    setError(loginError_, QStringLiteral("Legacy remote vault-password login is disabled. Unlock a local vault, then use Sync setup."));
}

void MainWindow::beginOpen() {
    if (cloudLogin_) {
        beginCloudLogin();
        return;
    }
    setError(loginError_, {});
    auto root = pathFromText(loginLocation_->text());
    if (root.empty()) {
        loginLocation_->setFocus();
        setError(loginError_, QStringLiteral("Choose a vault storage location."));
        return;
    }
    if (loginPassword_->text().isEmpty()) {
        loginPassword_->setFocus();
        setError(loginError_, QStringLiteral("Enter the vault password."));
        return;
    }

    // A swap keeps the vault open behind the lock screen. Check the password
    // and come back to that same vault; opening a second one would drop the share.
    const bool resumeShare = vault_ && vault_->is_unlocked();
    if (resumeShare) {
        // Compare directory identity, not spelling: the Windows picker can
        // change case, separators or aliases without choosing a different vault.
        std::error_code error;
        if (!std::filesystem::equivalent(root, vault_->root_path(), error) || error) {
            setError(loginError_, QStringLiteral("Stop sharing before opening another vault."));
            return;
        }
        // Validate the retained vault, never a path alias that could be retargeted.
        root = vault_->root_path();
    }
    auto password = std::make_shared<core::Secret>();
    if (auto captured = takeSecretFromLineEdit(loginPassword_)) {
        *password = std::move(*captured);
    } else {
        setError(loginError_, QStringLiteral(
            "This password could not be held in protected memory. Try a shorter one."));
        return;
    }
    setBusy(true);
    watcher_ = new QFutureWatcher<std::shared_ptr<VaultOperationResult>>(this);
    connect(watcher_, &QFutureWatcherBase::finished, this, [this] { finishOperation(); });
    watcher_->setFuture(QtConcurrent::run([root, password, resumeShare] {
        auto outcome = std::make_shared<VaultOperationResult>();
        if (resumeShare) {
            auto checked = core::Vault::validate_password(root, *password);
            if (!checked) {
                outcome->error = checked.error();
            } else if (!checked.value()) {
                outcome->error = core::VaultError{core::VaultErrorCode::WrongPassword, {}};
            } else {
                outcome->keys = deriveSyncKeys(root, *password);
                outcome->succeeded = true;
                outcome->resumed = true;
            }
            password->wipe();
            return outcome;
        }
        auto result = core::Vault::open(root, *password);
        if (result) {
            outcome->keys = deriveSyncKeys(root, *password);
            outcome->succeeded = true;
            outcome->vault = std::make_unique<core::Vault>(std::move(result.value()));
        } else {
            outcome->error = result.error();
        }
        password->wipe();
        return outcome;
    }));
}

void MainWindow::finishOperation() {
    auto* completedWatcher = watcher_;
    watcher_ = nullptr;
    const auto outcome = completedWatcher->result();
    completedWatcher->deleteLater();
    setupPassword_->clear();
    setupConfirmation_->clear();
    loginPassword_->clear();
    setBusy(false);

    if (!outcome || !outcome->succeeded) {
        const auto error = outcome
            ? outcome->error
            : core::VaultError{core::VaultErrorCode::DatabaseFailure, "worker returned no result"};
        const QString message = QString::fromUtf8(core::user_message(error.code).data());
        setError(pages_->currentIndex() == kSetupPage ? setupError_ : loginError_, message);
        return;
    }

    if (!outcome->resumed) {
        vault_ = std::shared_ptr<core::Vault>(std::move(outcome->vault));
        if (shareServer_) {
            shareServer_->setLocalVault(vault_);
        }
    }
    // A fresh set of sync keys for this unlock; the old material is wiped.
    syncKeys_.wipe();
    syncKeys_ = outcome->keys;
    QSettings settings;
    settings.setValue(QStringLiteral("vault/location"), textFromPath(vault_->root_path()));
    showUnlocked();
}

QVector<RemoteEntry> MainWindow::networkSelection(bool* allVisible) const {
    QSet<QString> paths;
    auto* view = qobject_cast<QAbstractItemView*>(galleryStack_->currentWidget());
    for (const auto& index : view->selectionModel()->selectedIndexes()) {
        if (index.column() == 0) paths.insert(index.data(kRemotePathRole).toString());
    }
    QVector<RemoteEntry> selected;
    for (const auto& entry : networkBrowser_->entries()) {
        if (paths.isEmpty() ? entry.name.contains(searchText_, Qt::CaseInsensitive)
                            : paths.contains(entry.path)) {
            selected.append(entry);
        }
    }
    if (allVisible) *allVisible = paths.isEmpty();
    return selected;
}

void MainWindow::networkMenu(QWidget* anchor) {
    CommandPopup menu(this);
    icons::apply(menu.addCommand(tr("New note"), 16), QStringLiteral("arke/rename"));
    icons::apply(menu.addCommand(tr("New record"), 17), QStringLiteral("arke/copy"));
    icons::apply(menu.addCommand(tr("Upload files…"), 6), QStringLiteral("arke/arrow-up"));
    icons::apply(menu.addCommand(tr("Upload folder…"), 7), QStringLiteral("arke/folder"));
    icons::apply(menu.addCommand(tr("New folder…"), 8), QStringLiteral("arke/folder-plus"));
    if (networkBrowser_->canManage())
        icons::apply(menu.addCommand(tr("Vault manager and Trash…"), 12), QStringLiteral("arke/settings"));
    bool all = false;
    if (!networkSelection(&all).isEmpty()) {
        icons::apply(menu.addCommand(all ? tr("Download visible items to…") : tr("Download selection to…"), 5),
            QStringLiteral("download"));
        icons::apply(menu.addCommand(all ? tr("Import visible items to vault…") : tr("Import selection to vault…"), 2),
            QStringLiteral("arke/folder-plus"));
    }
    const auto generation = galleryGeneration_;
    placePopup(&menu, anchor->mapToGlobal(QPoint(0, anchor->height())));
    const auto command = menu.exec();
    if (!networkMode_ || generation != galleryGeneration_) return;
    if (command == 16) beginNewNote();
    else if (command == 17) beginNewRecord();
    else if (command == 2) beginNetworkImport();
    else if (command >= 5) networkTransfer(command);
}

void MainWindow::networkTransfer(int command, QStringList sources) {
    if (!networkMode_ || !vault_ || !vault_->is_unlocked()) return;
    if (cloudState_->showingVaults) {
        showStatus(tr("Open a vault first."), false);
        return;
    }
    const auto location = networkBrowser_->location();
    const QString password = activeNetworkPassword_;
    const QString remoteLabel = activeNetworkPath_.isEmpty()
        ? activeNetworkName_ : activeNetworkName_ + QStringLiteral(" / ") + activeNetworkPath_;
    const QString currentPath = activeNetworkPath_;
    const auto localVault = vault_;
    QString destination, folder;
    QVector<RemoteEntry> selected;
    bool permanentDelete = false;
    switch (command) {
    case 5:
        selected = networkSelection();
        if (selected.isEmpty()) return;
        destination = WindowFilePicker::getExistingDirectory(this, tr("Download to"));
        if (destination.isEmpty()) return;
        break;
    case 6:
        if (sources.isEmpty()) sources = WindowFilePicker::getOpenFileNames(this, tr("Upload files"));
        if (sources.isEmpty()) return;
        break;
    case 7: {
        const auto path = WindowFilePicker::getExistingDirectory(this, tr("Upload folder"));
        if (path.isEmpty()) return;
        sources.append(path);
        break;
    }
    case 12: {
        if (!networkBrowser_->canManage()) return;
        auto url = QUrl(networkBrowser_->location().address);
        url.setPath(QStringLiteral("/.mvp-private/manage"));
        url.setUserInfo({});
        if (!QDesktopServices::openUrl(url)) showStatus(tr("Could not open the server settings."), true);
        return;
    }
    case 11: {
        if (!networkBrowser_->canDelete()) {
            showStatus(tr("This connection does not allow deleting."), true);
            return;
        }
        bool all = false;
        selected = networkSelection(&all);
        if (all) selected.clear();
        if (!sources.isEmpty() && std::none_of(selected.begin(), selected.end(),
                [&](const auto& item) { return item.path == sources.first(); })) {
            selected.clear();
            for (const auto& item : networkBrowser_->entries())
                if (item.path == sources.first()) selected.append(item);
        }
        if (selected.isEmpty()) {
            showStatus(tr("Select the files or folders to delete."), false);
            return;
        }
        permanentDelete = location.protocol != QStringLiteral("webdav");
        InWindowSheet confirm(this);
        confirm.setTitle(permanentDelete ? tr("Delete permanently?") : tr("Move to server Trash?"));
        confirm.setMessage(selected.size() == 1
            ? (permanentDelete
                ? tr("Delete “%1” from %2? This cannot be undone.").arg(selected.first().name, activeNetworkName_)
                : tr("Move “%1” to Trash on %2? Restore it from Server settings.").arg(selected.first().name, activeNetworkName_))
            : (permanentDelete
                ? tr("Delete %1 items and their contents from %2? This cannot be undone.").arg(selected.size()).arg(activeNetworkName_)
                : tr("Move %1 items and their contents to Trash on %2?").arg(selected.size()).arg(activeNetworkName_)));
        auto* cancel = confirm.addButton(tr("Cancel"), 0, false);
        confirm.addButton(permanentDelete ? tr("Delete") : tr("Move to Trash"), 1, true, QStringLiteral("arke/trash"));
        confirm.setDefaultAction(cancel);
        if (confirm.run() != 1) return;
        break;
    }
    case 9:
        if (galleryCache_->copiedLocal.isEmpty() || sources.size() != 1) return;
        break;
    case 8: {
        InWindowSheet prompt(this);
        prompt.setTitle(tr("New folder"));
        prompt.setMessage(tr("Name"));
        prompt.addTextEntry(QLineEdit::Normal, QString(), tr("Folder name"));
        prompt.addButton(tr("Cancel"), 0, false, QStringLiteral("x"));
        prompt.addButton(tr("Create"), 1, true, QStringLiteral("plus"));
        if (prompt.run() != 1) return;
        folder = prompt.text().trimmed();
        if (folder.isEmpty()) return;
        break;
    }
    default: return;
    }
    if (command == 11) {
        const QString title = selected.size() == 1 ? selected.first().name
            : tr("%1 items").arg(selected.size());
        enqueueCloudTransfer(title, permanentDelete ? tr("Delete") : tr("Trash"), remoteLabel,
            permanentDelete ? tr("Deleted") : tr("Server Trash"),
            [location, password, selected, permanentDelete](const TransferControl& control,
                    const TransferProgressFn& progress) {
                return deleteRemoteEntries(location, password, selected, permanentDelete, control, progress);
            });
        return;
    }
    if (command == 8) {
        enqueueCloudTransfer(folder, tr("Create folder"), remoteLabel,
            remoteLabel + QStringLiteral(" / ") + folder,
            [location, password, parent = currentPath, folder](const TransferControl& control,
                    const TransferProgressFn& progress) {
                return uploadRemotePaths(location, password, parent, {}, folder, control, progress);
            });
        return;
    }
    if (command == 9) {
        const QVector<qint64> copied = galleryCache_->copiedLocal;
        const bool moving = !cutItems_.empty();
        enqueueCloudTransfer(copied.size() == 1 ? tr("Local item") : tr("%1 local items").arg(copied.size()),
            moving ? tr("Move") : tr("Upload"), tr("Local vault"), remoteLabel,
            [location, password, parent = sources.value(0, currentPath), vault = localVault, copied, moving](
                    const TransferControl& control, const TransferProgressFn& progress) {
                return uploadRemoteVault(location, password, parent, vault, copied, control, progress, moving);
            });
        if (moving) clearCut();
        return;
    }
    if (command == 5) {
        const QString title = selected.size() == 1 ? selected.first().name
            : tr("%1 items").arg(selected.size());
        enqueueCloudTransfer(title, tr("Download"), remoteLabel, destination,
            [location, password, selected, destination](const TransferControl& control,
                    const TransferProgressFn& progress) {
                return downloadRemoteToFolder(location, password, selected, destination, control, progress, false);
            });
        return;
    }
    const QString title = sources.size() == 1 ? QFileInfo(sources.first()).fileName()
        : tr("%1 items").arg(sources.size());
    const QString source = sources.size() == 1 ? sources.first()
        : tr("%1 local items").arg(sources.size());
    enqueueCloudTransfer(title, tr("Upload"), source, remoteLabel,
        [location, password, parent = currentPath, sources](const TransferControl& control,
                const TransferProgressFn& progress) {
            return uploadRemotePaths(location, password, parent, sources, {}, control, progress);
        });
}

void MainWindow::beginNetworkImport() {
    if (!networkMode_ || !vault_ || !vault_->is_unlocked()) return;
    if (networkBrowser_->loading()) {
        showStatus(tr("Wait for the current operation to finish first."), true);
        return;
    }

    bool allVisible = false;
    auto selected = networkSelection(&allVisible);
    if (selected.isEmpty()) {
        showStatus(tr("There are no items here to import."), true);
        return;
    }

    const auto vault = vault_;
    const auto generation = galleryGeneration_;
    auto listed = vault->list_folders();
    if (!listed) {
        showStatus(vaultErrorText(listed.error()), true);
        return;
    }
    folders_ = std::move(listed.value());
    auto destination = currentFolderId_;
    const auto title = allVisible ? tr("Import all %1 visible items").arg(selected.size()) :
        selected.size() == 1 ? (selected.first().directory ? tr("Import folder to vault") : tr("Import file to vault")) :
                               tr("Import %1 selected items").arg(selected.size());
    if (!chooseFolder(title, {}, &destination, tr("Import"))) return;
    if (!networkMode_ || galleryGeneration_ != generation || vault_ != vault || !vault->is_unlocked()) return;
    importFromShare(std::move(selected), destination, networkBrowser_->location(), activeNetworkPassword_);
}

void MainWindow::importFromShare(QVector<RemoteEntry> selected, std::int64_t destination,
                                 const NetworkLocation& location, const QString& password, const bool move) {
    const auto vault = vault_;
    const QString title = selected.size() == 1 ? selected.first().name
        : tr("%1 items").arg(selected.size());
    const QString source = location.name + (activeNetworkPath_.isEmpty()
        ? QString() : QStringLiteral(" / ") + activeNetworkPath_);
    enqueueCloudTransfer(title, move ? tr("Move") : tr("Import"), source, tr("Local vault"),
        [location, password, selected, vault, destination, move](const TransferControl& control,
                const TransferProgressFn& progress) {
            return importRemoteToVault(location, password, selected, vault, destination, control, progress, move);
        });
}

void MainWindow::beginImport() {
    if (networkMode_) {
        beginNetworkImport();
        return;
    }
    if (!vault_ || !vault_->is_unlocked()) {
        return;
    }
    setError(galleryStatus_, {});
    const QStringList selected = WindowFilePicker::getOpenFileNames(
        this, QStringLiteral("Import files"), {},
        QStringLiteral("All files (*)"));
    if (selected.isEmpty()) {
        return;
    }
    std::vector<std::filesystem::path> sources;
    sources.reserve(static_cast<std::size_t>(selected.size()));
    for (const auto& entry : selected) {
        sources.push_back(pathFromText(entry));
    }
    beginImportMany(std::move(sources), currentFolderId_);
}

void MainWindow::beginImportFolder() {
    if (networkMode_) return;
    if (!vault_ || !vault_->is_unlocked() || batchBusy_) {
        return;
    }
    setError(galleryStatus_, {});
    const QString selected = WindowFilePicker::getExistingDirectory(
        this, QStringLiteral("Import a folder"), {},
        QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
    if (selected.isEmpty()) {
        return;
    }
    beginImportTree({pathFromText(selected)}, currentFolderId_);
}

void MainWindow::beginImportTree(
    std::vector<std::filesystem::path> sources, const std::int64_t folder_id,
    std::shared_ptr<QTemporaryDir> staging) {
    if (sources.empty()) {
        return;
    }
    if (!vault_ || !vault_->is_unlocked() || batchBusy_) {
        pendingExternal_.insert(pendingExternal_.end(), sources.begin(), sources.end());
        return;
    }
    batchBusy_ = true;
    batchLabel_ = QStringLiteral("Importing");
    setError(galleryStatus_, {});
    const auto vault = vault_;
    const auto shared_sources =
        std::make_shared<std::vector<std::filesystem::path>>(std::move(sources));
    importButton_->setEnabled(false);
    importFolderButton_->setEnabled(false);
    settingsButton_->setEnabled(false);
    showStatus(QStringLiteral("Importing…"), false);
    progressBar_->setRange(0, 1000);
    progressBar_->setValue(0);
    progressBar_->show();
    const auto folderId = folder_id;
    QMetaObject::invokeMethod(batchWorker_,
        [worker = batchWorker_, vault, sources = std::move(shared_sources), folderId,
         staging = std::move(staging)] {
            // The private download directory lives until the worker has read every file.
            worker->importTree(sources, vault, folderId);
        },
        Qt::QueuedConnection);
}

void MainWindow::acceptExternalPaths(const QStringList& paths) {
    showNormal();
    raise();
    activateWindow();
    for (const QString& path : paths) {
        if (!QFileInfo::exists(path)) {
            continue;
        }
        // The shell file association hands .mvpk packages to this app; they are
        // imported as packages, not as files for the library.
        if (path.endsWith(QStringLiteral(".mvpk"), Qt::CaseInsensitive)) {
            pendingPackageExternal_.push_back(path);
            continue;
        }
        pendingExternal_.push_back(pathFromText(path));
    }
    if (pendingExternal_.empty() && pendingPackageExternal_.isEmpty()) {
        return;
    }
    if (!vault_ || !vault_->is_unlocked()) {
        if (loginError_ != nullptr) {
            setError(loginError_, QStringLiteral("Unlock the vault to import what you sent."));
        }
        return;
    }
    flushExternalImports();
}

void MainWindow::flushExternalImports() {
    if (!vault_ || !vault_->is_unlocked() || batchBusy_) {
        return;
    }
    if (!pendingPackageExternal_.isEmpty()) {
        // A package import holds the batch slot, so media that arrived with it
        // waits for finishBatch() to call back into here.
        const QString package = pendingPackageExternal_.takeFirst();
        if (importPackagePath(package)) {
            return;
        }
        // Dismissing the password prompt drops the rest of the packages, but
        // still lets the media queue through.
        pendingPackageExternal_.clear();
    }
    if (pendingExternal_.empty()) {
        return;
    }
    auto paths = std::move(pendingExternal_);
    pendingExternal_.clear();
    beginImportTree(std::move(paths), currentFolderId_);
}

void MainWindow::beginImportMany(
    std::vector<std::filesystem::path> sources, const std::int64_t folder_id) {
    if (!vault_ || !vault_->is_unlocked() || batchBusy_) {
        return;
    }
    batchBusy_ = true;
    batchLabel_ = QStringLiteral("Importing");
    setError(galleryStatus_, {});
    const auto vault = vault_;
    const auto shared_sources =
        std::make_shared<std::vector<std::filesystem::path>>(std::move(sources));
    importButton_->setEnabled(false);
    importFolderButton_->setEnabled(false);
    settingsButton_->setEnabled(false);
    showStatus(QStringLiteral("Importing…"), false);
    progressBar_->setRange(0, 1000);
    progressBar_->setValue(0);
    progressBar_->show();
    // Run on the batch worker thread; progress/completion arrive as queued
    // signals so the UI stays fully responsive during the import.
    const auto folderId = folder_id;
    QMetaObject::invokeMethod(batchWorker_,
        [worker = batchWorker_, vault, sources = std::move(shared_sources), folderId] {
            worker->importFiles(sources, vault, folderId);
        },
        Qt::QueuedConnection);
}

void MainWindow::finishBatch(const bool ok, const QString& message, const int count) {
    const bool importedRemote = networkImportStop_ && !networkImportStop_->load();
    networkImportStop_.reset();
    const bool wasPeer = peerCopyActive_;
    batchBusy_ = false;
    peerCopyActive_ = false;
    importButton_->setEnabled(true);
    importFolderButton_->setEnabled(true);
    settingsButton_->setEnabled(true);
    if (wasPeer) {
        notePeerCopyFinished(ok, message);
        if (ok && message != QStringLiteral("Canceled.")) {
            showStatus(message, false);
        } else if (!ok && message != QStringLiteral("Canceled.")) {
            setError(galleryStatus_, message);
        }
        pumpPeerCopies();
        flushExternalImports();
        return;
    }
    progressBar_->hide();
    if (importedRemote && ok && networkMode_ && vault_ && vault_->is_unlocked()) {
        openFolder(networkImportTarget_);
    }
    if (!ok) {
        if (importedRemote) showStatus(message, true);
        else setError(galleryStatus_, message);
        pumpPeerCopies();
        flushExternalImports();
        return;
    }
    showStatus(message, false);
    // Imports appear one file at a time. Rebuilding the library here would
    // throw away the scroll position and redraw every row that is already shown.
    if (batchLabel_ != QStringLiteral("Importing")
        && batchLabel_ != QStringLiteral("Exporting")) {
        refreshTagFilter();
        refreshGallery();
    }
    pumpPeerCopies();
    flushExternalImports();
}

void MainWindow::openSync() {
    if (!vault_ || !vault_->is_unlocked() || pages_->currentWidget() != unlockedPage_) return;
    if (!syncEngine_) {
        syncEngine_ = new SyncEngine(vault_, syncKeys_, {}, this);
        connect(syncEngine_, &SyncEngine::libraryChanged, this, [this] { refreshGallery(); refreshTagFilter(); });
        connect(syncEngine_, &SyncEngine::changed, this, [this] {
            if (syncEngine_ && syncEngine_->failed()) showStatus(syncEngine_->status(), true);
        });
    }
    if (!syncPage_) {
        // The sync surface is a page in the content stack, like the player and
        // the text reader: same window, same chrome, no second frame.
        syncPage_ = new SyncPage(syncEngine_, vault_, contentStack_);
        connect(syncPage_, &SyncPage::closed, this, [this] {
            if (contentStack_ != nullptr && syncPage_ != nullptr
                && contentStack_->currentWidget() == syncPage_) {
                fadeStack(contentStack_, pages_);
            }
        });
        connect(syncPage_, &QObject::destroyed, this, [this] { syncPage_ = nullptr; });
    }
    fadeStack(contentStack_, syncPage_);
}
void MainWindow::closeSync() {
    if (contentStack_ != nullptr && syncPage_ != nullptr
        && contentStack_->currentWidget() == syncPage_ && pages_ != nullptr) {
        contentStack_->setCurrentWidget(pages_);
    }
    if (syncPage_) { contentStack_->removeWidget(syncPage_); delete syncPage_; syncPage_ = nullptr; }
    if (syncEngine_) { syncEngine_->stop(); delete syncEngine_; syncEngine_ = nullptr; }
}

void MainWindow::openPluginMusic(const QString& query) {
    if (!vault_ || !vault_->is_unlocked()) return;
    bool enabled = false;
    for (const auto& manifest : pluginHost_->manifests()) enabled |= manifest.protocol=="monochrome-tracks-v1" && pluginHost_->enabled(manifest.id);
    if (!enabled) return;
    if (!pluginMusic_) {
        pluginMusic_ = new MusicPluginPage(pluginHost_, contentStack_);
        contentStack_->addWidget(pluginMusic_);
        connect(pluginMusic_, &MusicPluginPage::closed, this, [this] {
            // Opened from the music library? Go back there rather than jumping
            // straight to the gallery: the provider is one tab of the page.
            if (musicLibrary_ != nullptr && contentStack_->indexOf(musicLibrary_) >= 0) {
                fadeStack(contentStack_, musicLibrary_);
                return;
            }
            contentStack_->setCurrentWidget(pages_);
        });
        connect(pluginMusic_, &MusicPluginPage::imported, this, [this] { refreshGallery(); });
    connect(pluginMusic_, &MusicPluginPage::catalogueFailed, this,
        [this](const QString& term, const QString& message) {
            if (!pluginFolder_ || term != pluginQuery_) {
                return;
            }
            if (pluginDeadline_ != nullptr) {
                pluginDeadline_->stop();
            }

            pluginCatalogue_ = QJsonObject();
            rebuildPluginFolder(QStringLiteral("Could not reach the provider · ") + message);
        });
    }
    pluginMusic_->setVault(vault_);
    contentStack_->setCurrentWidget(pluginMusic_);
    if (!query.isEmpty()) {
        pluginMusic_->searchFor(query);
    }
}

void MainWindow::openSoundCloud(const QString& query) {
    if (!vault_ || !vault_->is_unlocked() || contentStack_ == nullptr) return;
    bool enabled = false;
    for (const auto& manifest : pluginHost_->manifests())
        enabled |= manifest.protocol == "soundcloud-tracks-v1" && pluginHost_->enabled(manifest.id);
    if (!enabled) return;
    if (soundCloud_ == nullptr) {
        soundCloud_ = new SoundCloudPage(pluginHost_, contentStack_);
        contentStack_->addWidget(soundCloud_);
        connect(soundCloud_, &SoundCloudPage::closed, this, [this] {
            // Same rule as the other provider: back to the music library when
            // that is where the user came from.
            if (musicLibrary_ != nullptr && contentStack_->indexOf(musicLibrary_) >= 0) {
                fadeStack(contentStack_, musicLibrary_);
                return;
            }
            contentStack_->setCurrentWidget(pages_);
        });
        connect(soundCloud_, &SoundCloudPage::imported, this, [this] { refreshGallery(); });
        connect(soundCloud_, &SoundCloudPage::localPlaybackRequested, this,
            [this](qint64 id, const QString& title) {
                if (!vault_ || !vault_->is_unlocked() || id <= 0) return;
                auto* bar = ensureMusicPlayer();
                bar->playQueue(vault_, std::vector<MusicTrack>{{id, title}}, 0);
                bar->show();
            });
    }
    soundCloud_->setVault(vault_);
    contentStack_->setCurrentWidget(soundCloud_);
    if (!query.isEmpty()) soundCloud_->searchFor(query);
}

void MainWindow::openMusicLibrary() {
    if (!vault_ || !vault_->is_unlocked() || contentStack_ == nullptr) {
        return;
    }
    if (!closeText()) {
        return;
    }
    closePdf();
    if (musicLibrary_ == nullptr) {
        musicLibrary_ = new MusicLibraryPage(contentStack_);
        connect(musicLibrary_, &MusicLibraryPage::importRequested, this, [this] {
            if (batchBusy_ || !vault_ || !vault_->is_unlocked()) return;
            const auto session = vault_;
            const auto destination = currentFolderId_;
            const auto paths = WindowFilePicker::getOpenFileNames(this, tr("Import music"), {},
                tr("Audio files (*.mp3 *.m4a *.flac *.ogg *.wav *.opus *.aac *.wma);;All files (*)"));
            if (paths.isEmpty() || batchBusy_ || vault_ != session || !vault_->is_unlocked()) return;
            std::vector<std::filesystem::path> inputs;
            inputs.reserve(paths.size());
            for (const auto& file : paths) inputs.push_back(pathFromText(file));
            contentStack_->setCurrentWidget(pages_);
            beginImportMany(std::move(inputs), destination);
        });
        contentStack_->addWidget(musicLibrary_);
        connect(musicLibrary_, &MusicLibraryPage::closed, this, [this] {
            fadeStack(contentStack_, pages_);
            QTimer::singleShot(0, this, [this] { restoreGalleryFocus(); });
        });
    }
    musicLibrary_->setPlayer(ensureMusicPlayer());
    musicLibrary_->setVault(vault_);
    fadeStack(contentStack_, musicLibrary_);
    musicLibrary_->setFocus();
}

void MainWindow::ensurePluginPage() {
    if (pluginMusic_ != nullptr) {
        return;
    }
    pluginMusic_ = new MusicPluginPage(pluginHost_, contentStack_);
    contentStack_->addWidget(pluginMusic_);
    connect(pluginMusic_, &MusicPluginPage::closed, this, [this] {
        if (pluginFolder_) {
            leavePluginFolder();
        } else {
            contentStack_->setCurrentWidget(pages_);
        }
    });
    connect(pluginMusic_, &MusicPluginPage::imported, this, [this] { refreshGallery(); });
    connect(pluginMusic_, &MusicPluginPage::catalogueReady, this,
        [this](const QString& term, const QJsonObject& results) {
            if (!pluginFolder_ || term != pluginQuery_) {
                return;
            }
            if (pluginDeadline_ != nullptr) {
                pluginDeadline_->stop();
            }

            pluginCatalogue_ = results;
            rebuildPluginFolder();
        });
    // The album folder's track list. Opening it is a library folder open, not a
    // jump to the music page: the rows land in the same gallery.
    connect(pluginMusic_, &MusicPluginPage::albumTracksReady, this,
        [this](const QString& releaseId, const QJsonArray& tracks) {
            if (!pluginFolder_ || !pluginAlbumPending_ || releaseId != pluginAlbumId_) {
                return;
            }
            pluginAlbumPending_ = false;
            pluginAlbumTracks_ = tracks;
            if (pluginDeadline_ != nullptr) {
                pluginDeadline_->stop();
            }
            rebuildPluginFolder();
        });
    connect(pluginMusic_, &MusicPluginPage::albumTracksFailed, this,
        [this](const QString& releaseId, const QString& message) {
            if (!pluginFolder_ || !pluginAlbumPending_ || releaseId != pluginAlbumId_) {
                return;
            }
            pluginAlbumPending_ = false;
            pluginAlbumProblem_ = message;
            if (pluginDeadline_ != nullptr) {
                pluginDeadline_->stop();
            }
            rebuildPluginFolder();
        });
}

// A provider entry is a folder like any other, so the library's own chrome,
// rows and Back behaviour carry it: no separate browsing surface. The root is
// one mixed list - albums as folder rows, songs as music rows - and opening an
// album is just another folder inside the library.
void MainWindow::enterPluginFolder(const QString& term) {
    if (!vault_ || !vault_->is_unlocked() || iconList_ == nullptr) {
        return;
    }
    ensurePluginPage();
    pluginFolder_ = true;
    pluginQuery_ = term;
    pluginCatalogue_ = QJsonObject();
    pluginRows_.clear();
    pluginTrackItems_.clear();
    pluginAlbumId_.clear();
    pluginAlbumName_.clear();
    pluginAlbumTracks_ = QJsonArray();
    pluginAlbumProblem_.clear();
    pluginAlbumPending_ = false;
    // Rows, not tiles: this folder lists music the way the library lists it,
    // and every song row carries its own Download button.
    enterPluginListView();
    pluginMusic_->setVault(vault_);
    iconList_->clear();
    detailsTree_->clear();

    rebuildPluginFolder();
    armPluginDeadline(QStringLiteral("no answer within 12 s"));
    pluginMusic_->searchFor(term);
}

void MainWindow::leavePluginFolder() {
    if (pluginDeadline_ != nullptr) {
        pluginDeadline_->stop();
    }
    pluginFolder_ = false;
    pluginCatalogue_ = QJsonObject();
    pluginRows_.clear();
    pluginTrackItems_.clear();
    pluginAlbumId_.clear();
    pluginAlbumName_.clear();
    pluginAlbumTracks_ = QJsonArray();
    pluginAlbumProblem_.clear();
    pluginAlbumPending_ = false;
    syncPluginRowButtons();
    restorePluginViewMode();
    refreshGallery();
}

// The folder's own deadline: a provider that never answers must not leave the
// row at "Waiting" for the rest of the session. It covers the search and the
// album track list that replaces it once an album is opened.
void MainWindow::armPluginDeadline(const QString& message) {
    if (pluginDeadline_ == nullptr) {
        pluginDeadline_ = new QTimer(this);
        pluginDeadline_->setSingleShot(true);
    }
    pluginDeadline_->stop();
    pluginDeadline_->disconnect();
    connect(pluginDeadline_, &QTimer::timeout, this, [this, message] {
        if (!pluginFolder_) {
            return;
        }
        if (pluginAlbumPending_) {
            pluginAlbumPending_ = false;
            pluginAlbumProblem_ = message;
            rebuildPluginFolder();
        } else if (pluginCatalogue_.isEmpty()) {
            rebuildPluginFolder(message);
        }
    });
    pluginDeadline_->start(12000);
}

void MainWindow::openPluginAlbum(const int entry) {
    if (entry < 0 || entry >= static_cast<int>(pluginAlbumItems_.size())) {
        return;
    }
    const QJsonObject album = pluginAlbumItems_[static_cast<std::size_t>(entry)];
    const QString id = album.value(QStringLiteral("_id")).toString();
    if (id.isEmpty()) {
        return;
    }
    pluginAlbumId_ = id;
    pluginAlbumName_ = album.value(QStringLiteral("title")).toString();
    if (pluginAlbumName_.isEmpty()) {
        pluginAlbumName_ = QStringLiteral("this album");
    }
    pluginAlbumTracks_ = QJsonArray();
    pluginAlbumProblem_.clear();
    pluginAlbumPending_ = true;
    rebuildPluginFolder();
    ensurePluginPage();
    pluginMusic_->setVault(vault_);
    pluginMusic_->requestAlbumTracks(id);
    armPluginDeadline(QStringLiteral("no answer within 12 s"));
}

// One place for row activation, so double-click and Enter behave the same.
bool MainWindow::handlePluginRow(const int kind, const int entry) {
    if (!pluginFolder_) {
        return false;
    }
    if (kind == kKindPluginBack) {
        if (pluginAlbumId_.isEmpty()) {
            leavePluginFolder();
        } else {
            // Back from an album returns to the provider's mixed root list.
            pluginAlbumId_.clear();
            pluginAlbumName_.clear();
            pluginAlbumTracks_ = QJsonArray();
            pluginAlbumProblem_.clear();
            pluginAlbumPending_ = false;
            if (pluginDeadline_ != nullptr) {
                pluginDeadline_->stop();
            }
            rebuildPluginFolder();
        }
        return true;
    }
    if (kind == kKindPluginAlbum) {
        openPluginAlbum(entry);
        return true;
    }
    if (kind == kKindPluginEntry) {
        if (entry >= 0 && entry < static_cast<int>(pluginRows_.size())) {
            ensurePluginPage();
            pluginMusic_->activateItem(pluginRows_[static_cast<std::size_t>(entry)]);
        }
        return true;
    }
    return false;
}

// The provider folder is a list of rows even when the rest of the library is
// showing tiles. The saved view mode is restored on the way out.
void MainWindow::enterPluginListView() {
    if (galleryStack_ == nullptr || iconList_ == nullptr) {
        return;
    }
    if (!pluginViewModeSaved_) {
        pluginViewModeSaved_ = true;
        pluginSavedViewMode_ = viewModeCombo_ != nullptr ? viewModeCombo_->currentIndex() : 1;
    }
    if (viewModeCombo_ != nullptr) {
        QSignalBlocker blocker(viewModeCombo_);
        viewModeCombo_->setCurrentIndex(2);
        // The folder is a list of rows; a tile mode would hide the row buttons.
        viewModeCombo_->setEnabled(false);
    }
    if (viewModeGroup_ != nullptr) {
        if (QAbstractButton* button = viewModeGroup_->button(2)) {
            button->setChecked(true);
        }
        for (QAbstractButton* button : viewModeGroup_->buttons()) {
            button->setEnabled(false);
        }
    }
    iconList_->setViewMode(QListView::ListMode);
    iconList_->setIconSize(QSize(44, 44));
    iconList_->setGridSize(QSize());
    iconList_->setSpacing(0);
    iconList_->setUniformItemSizes(true);
    galleryStack_->setCurrentWidget(iconList_);
    layoutLibraryChrome();
}

void MainWindow::restorePluginViewMode() {
    if (!pluginViewModeSaved_) {
        return;
    }
    pluginViewModeSaved_ = false;
    if (viewModeCombo_ != nullptr) {
        viewModeCombo_->setEnabled(true);
    }
    if (viewModeGroup_ != nullptr) {
        for (QAbstractButton* button : viewModeGroup_->buttons()) {
            button->setEnabled(true);
        }
    }
    setViewMode(pluginSavedViewMode_);
}

// 1 ready, 2 busy (queued, downloading or encrypting), 3 saved, 4 failed.
int MainWindow::pluginRowState(const QString& trackId) const {
    if (pluginDownloads_ == nullptr) {
        return 1;
    }
    switch (pluginDownloads_->state(trackId)) {
    case PluginTrackDownloader::Saved:
        return 3;
    case PluginTrackDownloader::Failed:
        return 4;
    case PluginTrackDownloader::Queued:
    case PluginTrackDownloader::Fetching:
    case PluginTrackDownloader::Encrypting:
        return 2;
    default:
        return 1;
    }
}

void MainWindow::applyPluginRowState(const QString& trackId) {
    const int state = pluginRowState(trackId);
    bool changed = false;
    if (iconList_ != nullptr) {
        for (int i = 0; i < iconList_->count(); ++i) {
            QListWidgetItem* item = iconList_->item(i);
            if (item->data(kRowTrackIdRole).toString() != trackId) {
                continue;
            }
            if (item->data(kRowStateRole).toInt() != state) {
                item->setData(kRowStateRole, state);
                changed = true;
            }
        }
    }
    if (detailsTree_ != nullptr) {
        for (int i = 0; i < detailsTree_->topLevelItemCount(); ++i) {
            QTreeWidgetItem* item = detailsTree_->topLevelItem(i);
            if (item->data(0, kRowTrackIdRole).toString() != trackId) {
                continue;
            }
            if (item->data(0, kRowStateRole).toInt() != state) {
                item->setData(0, kRowStateRole, state);
                changed = true;
            }
        }
    }
    if (changed && iconList_ != nullptr) {
        iconList_->viewport()->update();
    }
    syncPluginRowButtons();
}

void MainWindow::ensurePluginDownloads() {
    if (pluginDownloads_ != nullptr) {
        return;
    }
    pluginDownloads_ = new PluginTrackDownloader(pluginHost_, this);
    connect(pluginDownloads_, &PluginTrackDownloader::stateChanged, this,
        [this](const QString& id, int, int percent) {
            pluginRowPercent_[id] = percent;
            applyPluginRowState(id);
        });
    connect(pluginDownloads_, &PluginTrackDownloader::finished, this,
        [this](const QString& id, const bool ok, const QString& message) {
            applyPluginRowState(id);
            if (ok) {
                // The vault changed; the library lists it again after Back.
                refreshGallery();
            } else if (!message.isEmpty()) {
                showStatus(QStringLiteral("Download failed: ") + message, true);
            }
        });
}

void MainWindow::startPluginDownload(const QString& trackId) {
    if (!pluginFolder_ || trackId.isEmpty() || !vault_ || !vault_->is_unlocked()
        || pluginHost_ == nullptr) {
        return;
    }
    const auto track = pluginTrackItems_.constFind(trackId);
    if (track == pluginTrackItems_.constEnd()) {
        return;
    }
    ensurePluginDownloads();
    pluginDownloads_->setVault(vault_);
    pluginDownloads_->enqueue(track.value());
    applyPluginRowState(trackId);
}

// The Download button is a widget over the row, so it follows the row's own
// rect. Rows that scrolled away -- or a view mode that has no rows -- release
// their button instead of leaving it floating over the wrong track.
void MainWindow::syncPluginRowButtons() {
    if (iconList_ == nullptr) {
        return;
    }
    struct Slot {
        QString trackId;
        QRect rect;
    };
    std::vector<Slot> rows;
    const bool listMode = pluginFolder_ && galleryStack_ != nullptr
        && galleryStack_->currentWidget() == iconList_
        && iconList_->viewMode() == QListView::ListMode;
    if (listMode) {
        const QRect area = iconList_->viewport()->rect();
        for (int i = 0; i < iconList_->count(); ++i) {
            QListWidgetItem* item = iconList_->item(i);
            const QString trackId = item->data(kRowTrackIdRole).toString();
            if (trackId.isEmpty()) {
                continue;
            }
            const QRect rect = iconList_->visualItemRect(item);
            if (!rect.isValid() || rect.height() < kRowButtonHeight || !rect.intersects(area)) {
                continue;
            }
            Slot slot;
            slot.trackId = trackId;
            slot.rect = rect;
            rows.push_back(slot);
        }
    }
    while (static_cast<int>(pluginRowButtons_.size()) < static_cast<int>(rows.size())) {
        auto* button = new QToolButton(iconList_->viewport());
        button->setObjectName(QStringLiteral("pluginRowDownload"));
        button->setCursor(Qt::PointingHandCursor);
        // Focus stays in the gallery, so Enter keeps activating the selected row.
        button->setFocusPolicy(Qt::NoFocus);
        button->setFixedSize(kRowButtonWidth, kRowButtonHeight);
        button->hide();
        connect(button, &QToolButton::clicked, this, [this, button] {
            startPluginDownload(button->property("trackId").toString());
        });
        pluginRowButtons_.push_back(button);
    }
    const bool dark = isDarkTheme();
    for (int i = 0; i < static_cast<int>(pluginRowButtons_.size()); ++i) {
        QToolButton* button = pluginRowButtons_[static_cast<std::size_t>(i)];
        if (i >= static_cast<int>(rows.size())) {
            button->hide();
            continue;
        }
        const Slot& slot = rows[static_cast<std::size_t>(i)];
        const int state = pluginDownloads_ != nullptr
            ? pluginDownloads_->state(slot.trackId)
            : PluginTrackDownloader::Idle;
        const int percent = pluginRowPercent_.value(slot.trackId, -1);
        QString text;
        QString look;
        switch (state) {
        case PluginTrackDownloader::Saved:
            text = QStringLiteral("Saved");
            look = QStringLiteral("saved");
            break;
        case PluginTrackDownloader::Failed:
            text = QStringLiteral("Retry");
            look = QStringLiteral("retry");
            break;
        case PluginTrackDownloader::Fetching:
            text = percent >= 0 ? QStringLiteral("Downloading… %1%").arg(percent)
                                : QStringLiteral("Downloading…");
            look = QStringLiteral("busy");
            break;
        case PluginTrackDownloader::Queued:
            text = QStringLiteral("Queued");
            look = QStringLiteral("busy");
            break;
        case PluginTrackDownloader::Encrypting:
            text = QStringLiteral("Saving…");
            look = QStringLiteral("busy");
            break;
        default:
            text = QStringLiteral("Download");
            look = QStringLiteral("ready");
            break;
        }
        if (button->property("trackId").toString() != slot.trackId) {
            button->setProperty("trackId", slot.trackId);
        }
        if (button->text() != text) {
            button->setText(text);
        }
        button->setEnabled(look == QStringLiteral("ready") || look == QStringLiteral("retry"));
        if (button->property("rowLook").toString() != look) {
            button->setProperty("rowLook", look);
            button->setStyleSheet(pluginRowButtonStyle(look, dark));
        }
        // A theme switch changes only the colours: the look name stays the same,
        // so the stylesheet has to be keyed on the theme as well.
        if (button->property("rowDark").isValid() != true || button->property("rowDark").toBool() != dark) {
            button->setProperty("rowDark", dark);
            button->setStyleSheet(pluginRowButtonStyle(look, dark));
        }
        button->setGeometry(slot.rect.right() - kRowButtonReserve + 8,
            slot.rect.center().y() - kRowButtonHeight / 2, kRowButtonWidth, kRowButtonHeight);
        button->show();
        button->raise();
    }
}

void MainWindow::updatePluginFolderStatus(const int songs, const int albums) {
    if (statusCountLabel_ == nullptr) {
        return;
    }
    if (pluginAlbumId_.isEmpty()) {
        setFooterSummary(QStringLiteral("%1 items · %2 songs · %3 albums")
            .arg(songs + albums)
            .arg(songs)
            .arg(albums));
    } else {
        setFooterSummary(
            QStringLiteral("%1 tracks · %2").arg(songs).arg(pluginAlbumName_));
    }
    if (emptyState_ != nullptr) {
        if (songs + albums == 0) {
            emptyState_->setText(pluginAlbumId_.isEmpty()
                ? QStringLiteral("Nothing here for this search.")
                : QStringLiteral("This album listed no tracks."));
            emptyState_->show();
            layoutLibraryChrome();
        } else {
            emptyState_->hide();
        }
    }
}

void MainWindow::rebuildPluginFolder(const QString& problem) {
    if (!pluginFolder_ || iconList_ == nullptr || detailsTree_ == nullptr) {
        return;
    }
    iconList_->clear();
    detailsTree_->clear();
    pluginRows_.clear();
    pluginTrackItems_.clear();
    pluginAlbumItems_.clear();
    constexpr qlonglong kSynthetic = -910000;

    auto addRow = [&](const int kind, const qlonglong id, const QString& label,
                      const QString& note, const int entry,
                      const QPixmap& pixmap = QPixmap(folderPixmap())) {
        addLibraryEntry(iconList_, detailsTree_, id, kind, label, note, pixmap);
        QListWidgetItem* iconRow = iconList_->item(iconList_->count() - 1);
        QTreeWidgetItem* treeRow = detailsTree_->topLevelItem(detailsTree_->topLevelItemCount() - 1);
        if (iconRow != nullptr) {
            iconRow->setData(Qt::UserRole + 12, kind);
            iconRow->setData(Qt::UserRole + 21, entry);
        }
        if (treeRow != nullptr) {
            treeRow->setData(0, Qt::UserRole + 12, kind);
            treeRow->setData(0, Qt::UserRole + 21, entry);
        }
    };

    // A provider song is the library's normal music row: the title, then the
    // artist · duration line, with its Download button on the right.
    auto addTrackRow = [&](const QJsonObject& value) {
        QJsonObject item = value;
        QString id = item.value(QStringLiteral("trackId")).toString(
            item.value(QStringLiteral("_id")).toString());
        if (id.isEmpty()) {
            id = item.value(QStringLiteral("id")).toString();
        }
        if (id.isEmpty()) {
            return;
        }
        item.insert(QStringLiteral("_id"), id);
        item.insert(QStringLiteral("_kind"), 1);
        QString title = item.value(QStringLiteral("title")).toString();
        if (title.isEmpty()) {
            title = item.value(QStringLiteral("name")).toString();
        }
        if (title.isEmpty()) {
            title = QStringLiteral("Untitled");
        }
        const QString artists = pluginArtistNames(item);
        const QString duration = pluginDurationText(item);
        QString detail = artists;
        if (!duration.isEmpty()) {
            detail = artists.isEmpty() ? duration
                                       : artists + QStringLiteral(" · ") + duration;
        }
        if (detail.isEmpty()) {
            detail = QStringLiteral("Song");
        }
        pluginRows_.push_back(item);
        pluginTrackItems_.insert(id, item);
        const int state = pluginRowState(id);
        addRow(kKindPluginEntry, kSynthetic - 100 - static_cast<qlonglong>(pluginRows_.size()),
               title, detail, static_cast<int>(pluginRows_.size() - 1), musicPlaceholder(96));
        QListWidgetItem* iconRow = iconList_->item(iconList_->count() - 1);
        if (iconRow != nullptr) {
            iconRow->setData(kRowSubtitleRole, detail);
            iconRow->setData(kRowTrackIdRole, id);
            iconRow->setData(kRowStateRole, state);
            iconRow->setToolTip(detail.isEmpty() ? title : title + QStringLiteral("\n") + detail);
        }
        QTreeWidgetItem* treeRow = detailsTree_->topLevelItem(detailsTree_->topLevelItemCount() - 1);
        if (treeRow != nullptr) {
            treeRow->setText(2, duration);
            treeRow->setData(0, kRowSubtitleRole, detail);
            treeRow->setData(0, kRowTrackIdRole, id);
            treeRow->setData(0, kRowStateRole, state);
        }
    };

    QString provider = QStringLiteral("the provider");
    for (const auto& manifest : pluginHost_->manifests()) {
        if (manifest.protocol == "monochrome-tracks-v1" && pluginHost_->enabled(manifest.id)) {
            provider = manifest.name;
            break;
        }
    }

    const bool albumOpen = !pluginAlbumId_.isEmpty();
    addRow(kKindPluginBack, kSynthetic,
           albumOpen ? QStringLiteral("\u2039 Back to ") + provider
                     : QStringLiteral("\u2039 Back to library"),
           QStringLiteral("Folder"), -1);

    if (!albumOpen) {
        if (pluginCatalogue_.isEmpty()) {
            addRow(kKindPluginEntry, kSynthetic - 1,
                   problem.isEmpty()
                       ? QStringLiteral("Searching %1 for \u201C%2\u201D\u2026")
                             .arg(provider, pluginQuery_)
                       : QStringLiteral("Could not reach %1 · %2").arg(provider, problem),
                   QStringLiteral("Waiting"), -1);
            updatePluginFolderStatus(0, 0);
            iconList_->doItemsLayout();
            syncPluginRowButtons();
            return;
        }
        // Albums, then songs, in one list: an album is a folder inside the
        // provider, a song is a track that saves from its own row.
        const QJsonArray albums = pluginArray(pluginCatalogue_,
            {QStringLiteral("releases"), QStringLiteral("albums"), QStringLiteral("singles"),
                QStringLiteral("compilations")});
        for (const auto& value : albums) {
            QJsonObject item = value.toObject();
            QString id = item.value(QStringLiteral("releaseId")).toString(
                item.value(QStringLiteral("id")).toString());
            if (id.isEmpty()) {
                continue;
            }
            item.insert(QStringLiteral("_id"), id);
            item.insert(QStringLiteral("_kind"), 3);
            QString title = item.value(QStringLiteral("title")).toString();
            if (title.isEmpty()) {
                title = item.value(QStringLiteral("name")).toString();
            }
            if (title.isEmpty()) {
                title = QStringLiteral("Untitled album");
            }
            const QString artists = pluginArtistNames(item);
            pluginAlbumItems_.push_back(item);
            addRow(kKindPluginAlbum,
                   kSynthetic - 300 - static_cast<qlonglong>(pluginAlbumItems_.size()), title,
                   artists.isEmpty() ? QStringLiteral("Album")
                                     : artists + QStringLiteral(" · Album"),
                   static_cast<int>(pluginAlbumItems_.size() - 1));
        }
        const QJsonArray songs = pluginArray(pluginCatalogue_,
            {QStringLiteral("tracks"), QStringLiteral("topTracks")});
        for (const auto& value : songs) {
            addTrackRow(value.toObject());
        }
        updatePluginFolderStatus(static_cast<int>(pluginRows_.size()),
                                 static_cast<int>(pluginAlbumItems_.size()));
        iconList_->doItemsLayout();
        syncPluginRowButtons();
        return;
    }

    // An album folder: only its tracks, in the same music rows as the root.
    if (pluginAlbumPending_) {
        addRow(kKindPluginEntry, kSynthetic - 2,
               QStringLiteral("Loading %1\u2026").arg(pluginAlbumName_),
               QStringLiteral("Waiting"), -1);
    } else if (pluginAlbumTracks_.isEmpty()) {
        addRow(kKindPluginEntry, kSynthetic - 2,
               pluginAlbumProblem_.isEmpty()
                   ? QStringLiteral("%1 listed no tracks").arg(pluginAlbumName_)
                   : QStringLiteral("%1 · %2").arg(pluginAlbumName_, pluginAlbumProblem_),
               QStringLiteral("Album"), -1);
    } else {
        for (const auto& value : pluginAlbumTracks_) {
            addTrackRow(value.toObject());
        }
    }
    updatePluginFolderStatus(static_cast<int>(pluginRows_.size()), 0);
    iconList_->doItemsLayout();
    syncPluginRowButtons();
}

// Searching the library also asks the enabled provider whether it has
// anything under that name, as one extra entry above the results.
void MainWindow::offerPluginSearchRow() {
    if (searchText_.isEmpty() || iconList_ == nullptr || detailsTree_ == nullptr
        || pluginHost_ == nullptr || !vault_ || !vault_->is_unlocked()) {
        return;
    }
    QString name;
    for (const auto& manifest : pluginHost_->manifests()) {
        if (manifest.protocol == "monochrome-tracks-v1" && pluginHost_->enabled(manifest.id)) {
            name = manifest.name;
            break;
        }
    }
    if (name.isEmpty()) {
        return;
    }
    const QString label = QStringLiteral("Search %1 for “%2”").arg(name, searchText_);
    constexpr qlonglong kPluginSearchId = -900001;
    addLibraryEntry(iconList_, detailsTree_, kPluginSearchId, kKindPluginSearch, label,
                    QStringLiteral("Plugin"));
    if (iconList_->count() > 0) {
        iconList_->insertItem(0, iconList_->takeItem(iconList_->count() - 1));
        iconList_->item(0)->setData(Qt::UserRole + 12, kKindPluginSearch);
    }
    if (detailsTree_->topLevelItemCount() > 0) {
        detailsTree_->insertTopLevelItem(
            0, detailsTree_->takeTopLevelItem(detailsTree_->topLevelItemCount() - 1));
        detailsTree_->topLevelItem(0)->setData(0, Qt::UserRole + 12, kKindPluginSearch);
    }
}

void MainWindow::openExtensionTools(const QString& id) {
    if(!vault_ || !vault_->is_unlocked())return;
    bool enabled=false;
    for(const auto& m:pluginHost_->manifests())enabled |= m.protocol=="megavault-actions-v1" && pluginHost_->enabled(m.id);
    if(!enabled)return;
    if(!extensionTools_) {
        extensionTools_=new ExtensionToolsPage(pluginHost_,contentStack_);contentStack_->addWidget(extensionTools_);
        connect(extensionTools_,&ExtensionToolsPage::closed,this,[this]{contentStack_->setCurrentWidget(pages_);});
    }
    if(!id.isEmpty())extensionTools_->selectExtension(id);
    contentStack_->setCurrentWidget(extensionTools_);
}

void MainWindow::openSettings() {
    if (!vault_ || !vault_->is_unlocked()) {
        return;
    }
    setError(galleryStatus_, {});
    if (!settingsPage_) {
        auto* page = new SettingsDialog(vault_, contentStack_, pluginHost_);
        settingsPage_ = page;
        contentStack_->addWidget(page);
        connect(page, &SettingsDialog::settingsChanged, this, [this] {
            refreshTagFilter();
            refreshGallery();
            resetAutoLock();
        });
        connect(page, &SettingsDialog::appearanceChanged, this, [this] {
            setThemeMode(savedThemeMode());
            if (explorer_) {
                explorer_->reloadLayout();
                explorer_->applyColors();
            }
            update();
        });
        connect(page, &SettingsDialog::musicPlayerChanged, this, [this] {
            if (musicWindow_ != nullptr) {
                musicWindow_->reloadDisplaySettings();
            }
        });
        connect(page, &SettingsDialog::updateCheckRequested, this, [this] { beginUpdateCheck(true); });
        // A template is a record document, so the record editor is the editor for it.
        connect(page, &SettingsDialog::openTemplateRequested, this,
            [this](qlonglong id, const QString& name) {
                beginRecord(static_cast<std::int64_t>(id), name);
            });
        connect(page, &SettingsDialog::updatePreferencesChanged, this, [this] { configureUpdateChecks(); });
        connect(page, &SettingsDialog::passwordChanged, this, [this] {
            // The sync key comes from the vault password, so every engine and
            // key derived from the old one is now stale. Drop them; the next
            // unlock derives from the new password and the re-sealed state.
            if (syncPage_ != nullptr) {
                contentStack_->removeWidget(syncPage_);
                syncPage_->deleteLater();
                syncPage_ = nullptr;
            }
            if (syncEngine_ != nullptr) {
                syncEngine_->stop();
                syncEngine_->deleteLater();
                syncEngine_ = nullptr;
            }
            syncKeys_.wipe();
            setError(galleryStatus_, QStringLiteral(
                "Password changed. Sync is locked until you unlock the vault again; "
                "items already shared stay readable to your other devices."));
        });
        connect(page, &SettingsDialog::closed, this, [this, page] {
            if (settingsPage_ != page) return;
            settingsPage_ = nullptr;
            contentStack_->setCurrentWidget(pages_);
            contentStack_->removeWidget(page);
            page->deleteLater();
            restoreGalleryFocus();
            decorateVisible();
        });
        connect(page, &QObject::destroyed, this, [this, page] {
            if (settingsPage_ == page) settingsPage_ = nullptr;
        });
    }
    settingsPage_->setUpdateStatus(updateStatus_.isEmpty()
        ? QStringLiteral("Installed version %1").arg(installedVersion()) : updateStatus_,
        updateChecking_ || updateInstalling_);
    contentStack_->setCurrentWidget(settingsPage_);
    settingsPage_->setFocus();
}

void MainWindow::configureUpdateChecks() {
    const QSettings preferences;
    const bool automatic = preferences.value(QStringLiteral("updates/checkAutomatically"), true).toBool();
    const bool beta = preferences.value(QStringLiteral("updates/includeBeta"), false).toBool();
    if (beta != updateChannelBeta_ && !updateVersion_.isEmpty()) {
        updateVersion_.clear();
        updateUrl_.clear();
        updatePayload_.clear();
        updateButton_->hide();
    }
    if (automatic && appUpdateSupported()) {
        updateCheckTimer_->start();
        beginUpdateCheck();
    } else {
        updateCheckTimer_->stop();
    }
}

void MainWindow::beginUpdateCheck(const bool manual) {
    if (updateChecking_ || updateInstalling_ || updateButton_ == nullptr) return;
    if (!appUpdateSupported()) {
        updateStatus_ = QStringLiteral("In-app updates are not available on this platform.");
        if (settingsPage_) settingsPage_->setUpdateStatus(updateStatus_);
        return;
    }
    QSettings preferences;
    const bool beta = preferences.value(QStringLiteral("updates/includeBeta"), false).toBool();
    if (!manual) {
        if (!preferences.value(QStringLiteral("updates/checkAutomatically"), true).toBool()) return;
        const QDateTime last = preferences.value(QStringLiteral("updates/lastCheckUtc")).toDateTime();
        const qint64 elapsed = last.secsTo(QDateTime::currentDateTimeUtc());
        if (last.isValid() && elapsed >= 0 && elapsed < 6 * 60 * 60
            && preferences.value(QStringLiteral("updates/lastCheckBeta"), false).toBool() == beta) return;
    }
    preferences.setValue(QStringLiteral("updates/lastCheckUtc"), QDateTime::currentDateTimeUtc());
    preferences.setValue(QStringLiteral("updates/lastCheckBeta"), beta);
    updateChecking_ = true;
    updateChannelBeta_ = beta;
    updateStatus_ = QStringLiteral("Checking for updates…");
    if (settingsPage_) settingsPage_->setUpdateStatus(updateStatus_, true);
    auto* watcher = new QFutureWatcher<UpdateCheckOutcome>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, beta] {
        const UpdateCheckOutcome outcome = watcher->result();
        watcher->deleteLater();
        updateChecking_ = false;
        const QSettings preferences;
        if (beta != preferences.value(QStringLiteral("updates/includeBeta"), false).toBool()) {
            updateStatus_ = QStringLiteral("Update channel changed. Check again for the selected channel.");
            if (settingsPage_) settingsPage_->setUpdateStatus(updateStatus_);
            configureUpdateChecks();
            return;
        }
        if (!outcome.error.isEmpty()) {
            updateStatus_ = outcome.error;
            if (settingsPage_) settingsPage_->setUpdateStatus(updateStatus_);
            return;
        }
        if (outcome.version.isEmpty()) {
            updateStatus_ = QStringLiteral("You’re up to date · Version %1").arg(installedVersion());
            updateVersion_.clear();
            updateUrl_.clear();
            updatePayload_.clear();
            updateButton_->hide();
            if (settingsPage_) settingsPage_->setUpdateStatus(updateStatus_);
            return;
        }
        if (updateVersion_ != outcome.version) updatePayload_.clear();
        updateVersion_ = outcome.version;
        updateUrl_ = outcome.url;
        updateSize_ = outcome.size;
        updateStatus_ = QStringLiteral("Version %1 is available.").arg(updateVersion_);
        if (settingsPage_) settingsPage_->setUpdateStatus(updateStatus_);
        updateButton_->setToolTip(
            QStringLiteral("Download and install version %1").arg(updateVersion_));
        updateButton_->show();
        if (preferences.value(QStringLiteral("updates/checkAutomatically"), true).toBool()
            && preferences.value(QStringLiteral("updates/downloadAutomatically"), false).toBool()) {
            beginUpdateInstall(true);
        }
    });
    watcher->setFuture(QtConcurrent::run([beta] {
        UpdateCheckOutcome outcome;
        AppRelease release;
        if (!fetchLatestRelease(installedVersion(), &release, &outcome.error, beta)) {
            return outcome;
        }
        outcome.version = release.version;
        outcome.url = release.url.toString();
        outcome.size = release.size;
        return outcome;
    }));
}

void MainWindow::beginUpdateInstall(const bool automatic) {
    if (updateInstalling_ || updateVersion_.isEmpty()) {
        return;
    }
    if (!updatePayload_.isEmpty()) {
        if (!automatic) offerUpdateRestart();
        return;
    }
    updateInstalling_ = true;
    updateButton_->setEnabled(false);
    if (!batchBusy_) {
        progressBar_->setRange(0, 1000);
        progressBar_->setValue(0);
        progressBar_->show();
    }
    updateStatus_ = QStringLiteral("Downloading update…");
    if (settingsPage_) settingsPage_->setUpdateStatus(updateStatus_, true);
    showStatus(updateStatus_, false);

    AppRelease release;
    release.version = updateVersion_;
    release.url = QUrl(updateUrl_);
    release.size = updateSize_;
    // The worker reports progress with queued calls, which a guard keeps from
    // reaching a window that is already gone.
    const QPointer<MainWindow> guard(this);
    auto* watcher = new QFutureWatcher<UpdateInstallOutcome>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, release, automatic] {
        const UpdateInstallOutcome outcome = watcher->result();
        watcher->deleteLater();
        updateInstalling_ = false;
        if (!batchBusy_) progressBar_->hide();
        if (updateButton_ != nullptr) {
            updateButton_->setEnabled(true);
        }
        if (!outcome.error.isEmpty()) {
            updateStatus_ = outcome.error;
            if (settingsPage_) settingsPage_->setUpdateStatus(updateStatus_);
            showStatus(outcome.error, true);
            return;
        }
        if (updateVersion_ != release.version) {
            updateStatus_ = QStringLiteral("Update channel changed; the old download will not be installed.");
            if (settingsPage_) settingsPage_->setUpdateStatus(updateStatus_);
            return;
        }
        updatePayload_ = outcome.payload;
        updateStatus_ = QStringLiteral("Version %1 is ready. Use the update button to restart and install.").arg(release.version);
        if (settingsPage_) settingsPage_->setUpdateStatus(updateStatus_);
        showStatus(updateStatus_, false);
        // Background downloads never quit an open vault without consent.
        if (!automatic) offerUpdateRestart();
    });
    watcher->setFuture(QtConcurrent::run([release, guard] {
        UpdateInstallOutcome outcome;
        const QString folder = updateFolder(release.version);
        QDir().mkpath(folder);
        const QString package = folder + QLatin1Char('/') + QFileInfo(release.url.path()).fileName();
        const auto progress = [guard](const qint64 done, const qint64 total) {
            if (guard != nullptr) {
                QMetaObject::invokeMethod(guard, [guard, done, total] {
                    if (guard != nullptr) {
                        guard->setUpdateProgress(done, total);
                    }
                }, Qt::QueuedConnection);
            }
            return true;
        };
        if (!downloadRelease(release, package, progress, &outcome.error)) {
            return outcome;
        }
        stageRelease(package, &outcome.payload, &outcome.error);
        return outcome;
    }));
}

void MainWindow::setUpdateProgress(const qint64 done, const qint64 total) {
    if (progressBar_ == nullptr || batchBusy_) {
        return;
    }
    if (total > 0) {
        progressBar_->setRange(0, 1000);
        progressBar_->setValue(static_cast<int>((done * 1000) / total));
    } else {
        // GitHub reported no length: show the bar working instead of a number.
        progressBar_->setRange(0, 0);
    }
}

void MainWindow::offerUpdateRestart() {
    if (updatePayload_.isEmpty()) {
        return;
    }
    AppRelease release;
    release.version = updateVersion_;
    release.url = QUrl(updateUrl_);
    release.size = updateSize_;

    InWindowSheet confirm(this);
    confirm.setTitle(QStringLiteral("Update ready"));
    confirm.setMessage(QStringLiteral("Version %1 has been downloaded. "
        "MegaVaultProtect closes, replaces its files and starts again.").arg(release.version));
    confirm.addButton(QStringLiteral("Later"), 0, false);
    confirm.addButton(QStringLiteral("Restart and install"), 1, true, QStringLiteral("refresh-cw"));
    if (confirm.run() != 1) {
        showStatus(QStringLiteral("Version %1 is ready. Use the update button when you want to install.").arg(release.version), false);
        return;
    }
    if (batchBusy_) {
        showStatus(QStringLiteral("An import is still running. Try again when it finishes."), true);
        return;
    }
    QString error;
    if (!applyRelease(release, updatePayload_, &error)) {
        showStatus(error, true);
        return;
    }
    showStatus(QStringLiteral("Installing version %1…").arg(release.version), false);
    // The helper waits for this process to exit before it swaps the files.
    QTimer::singleShot(300, qApp, [] { QCoreApplication::quit(); });
}

void MainWindow::beginRestoreSelected() {
    if (!vault_ || !vault_->is_unlocked() || batchBusy_) {
        return;
    }
    batchBusy_ = true;
    batchLabel_ = QStringLiteral("Restoring");
    setError(galleryStatus_, {});
    const auto ids = selectedVideoIds();
    if (ids.empty()) {
        batchBusy_ = false;
        setError(galleryStatus_, QStringLiteral("Select one or more items to restore."));
        return;
    }
    const QString target = WindowFilePicker::getExistingDirectory(
        this, QStringLiteral("Restore selected items"), {},
        QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
    if (target.isEmpty()) {
        batchBusy_ = false;
        return;
    }
    const auto vault = vault_;
    const auto shared_ids = std::make_shared<std::vector<std::int64_t>>(ids);
    const auto shared_dir = std::make_shared<std::filesystem::path>(pathFromText(target));
    importButton_->setEnabled(false);
    importFolderButton_->setEnabled(false);
    settingsButton_->setEnabled(false);
    showStatus(QStringLiteral("Restoring…"), false);
    progressBar_->setRange(0, 1000);
    progressBar_->setValue(0);
    progressBar_->show();
    // Run on the batch worker thread; progress/completion arrive as queued
    // signals so the UI stays fully responsive during the restore.
    QMetaObject::invokeMethod(batchWorker_,
        [worker = batchWorker_, vault, ids = std::move(shared_ids), dir = std::move(shared_dir)] {
            worker->restoreVideos(ids, dir, vault);
        },
        Qt::QueuedConnection);
}

namespace {

QString packageSegment(QString name) {
    name.replace(QRegularExpression(QStringLiteral(R"([\\/:*?"<>|\x00-\x1F\x7F])")),
        QStringLiteral("_"));
    name = name.trimmed();
    while (!name.isEmpty()
        && (name.endsWith(QLatin1Char(' ')) || name.endsWith(QLatin1Char('.')))) {
        name.chop(1);
    }
    if (name.isEmpty() || name == QStringLiteral(".") || name == QStringLiteral("..")) {
        name = QStringLiteral("_");
    }
    const QString upper = name.toUpper();
    if (upper == QStringLiteral("CON") || upper == QStringLiteral("PRN")
        || upper == QStringLiteral("AUX") || upper == QStringLiteral("NUL")
        || QRegularExpression(QStringLiteral("^(COM|LPT)[1-9]$")).match(upper).hasMatch()) {
        name += QLatin1Char('_');
    }
    if (name.size() > 120) {
        name.truncate(120);
        while (!name.isEmpty()
            && (name.endsWith(QLatin1Char(' ')) || name.endsWith(QLatin1Char('.')))) {
            name.chop(1);
        }
        if (name.isEmpty()) {
            name = QStringLiteral("_");
        }
    }
    return name;
}

std::string claimPackagePath(std::unordered_set<std::string>& used, const QString& relative) {
    QString candidate = relative;
    const int slash = relative.lastIndexOf(QLatin1Char('/'));
    const int dot = relative.lastIndexOf(QLatin1Char('.'));
    const bool hasExtension = dot > slash;
    const QString stem = hasExtension ? relative.left(dot) : relative;
    const QString extension = hasExtension ? relative.mid(dot) : QString();
    for (int suffix = 2; suffix < 500; ++suffix) {
        const std::string key = candidate.toUtf8().toStdString();
        if (used.count(key) == 0U) {
            used.insert(key);
            return key;
        }
        candidate = stem + QStringLiteral(" (") + QString::number(suffix) + QLatin1Char(')') + extension;
    }
    const std::string fallback = candidate.toUtf8().toStdString();
    used.insert(fallback);
    return fallback;
}

struct PackagePassword {
    bool accepted{false};
    QString password;
    bool compress{true};
};

PackagePassword askPackagePassword(QWidget* parent, const bool exporting) {
    InWindowSheet dialog(parent);
    dialog.setTitle(exporting
        ? QStringLiteral("Export package")
        : QStringLiteral("Import package"));
    dialog.setMessage(exporting
        ? QStringLiteral("This password locks the package. It is separate from the vault password.")
        : QStringLiteral("Enter the password that was set when this package was created."));
    auto* password = new QLineEdit();
    password->setEchoMode(QLineEdit::Password);
    password->setPlaceholderText(QStringLiteral("Package password"));
    dialog.body()->addWidget(password);
    addCapsLockHint(password, dialog.body());
    QLineEdit* confirm = nullptr;
    QCheckBox* compress = nullptr;
    if (exporting) {
        confirm = new QLineEdit();
        confirm->setEchoMode(QLineEdit::Password);
        confirm->setPlaceholderText(QStringLiteral("Confirm password"));
        dialog.body()->addWidget(confirm);
        addCapsLockHint(confirm, dialog.body());
        compress = new QCheckBox(QStringLiteral("Compress the files"));
        compress->setChecked(true);
        dialog.body()->addWidget(compress);
    }
    dialog.addButton(QStringLiteral("Cancel"), 0, false, QStringLiteral("x"));
    auto* ok = new QPushButton(exporting
        ? QStringLiteral("Export")
        : QStringLiteral("Import"));
    ok->setObjectName(QStringLiteral("inWindowPrimary"));
    ok->setCursor(Qt::PointingHandCursor);
    ok->setFocusPolicy(Qt::NoFocus);
    dialog.addButtonWidget(ok);
    QObject::connect(password, &QLineEdit::returnPressed, ok, &QPushButton::click);
    QObject::connect(ok, &QPushButton::clicked, &dialog, [&dialog, password, confirm] {
        if (password->text().isEmpty()) {
            dialog.setMessage(QStringLiteral("Enter a password."), true);
            return;
        }
        if (confirm != nullptr && password->text() != confirm->text()) {
            dialog.setMessage(QStringLiteral("The password confirmation does not match."), true);
            return;
        }
        dialog.finish(1);
    });
    password->setFocus();
    PackagePassword result;
    if (dialog.run() != 1) {
        return result;
    }
    result.accepted = true;
    result.password = password->text();
    result.compress = compress == nullptr || compress->isChecked();
    password->clear();
    if (confirm != nullptr) {
        confirm->clear();
    }
    return result;
}

} // namespace

void MainWindow::beginExportPackage(const std::int64_t only_folder_id) {
    if (!vault_ || !vault_->is_unlocked() || batchBusy_) {
        return;
    }
    auto listed_folders = vault_->list_folders();
    if (!listed_folders) {
        setError(galleryStatus_, vaultErrorText(listed_folders.error()));
        galleryStatus_->setVisible(true);
        return;
    }
    folders_ = std::move(listed_folders.value());
    auto listed_videos = vault_->list_videos();
    if (!listed_videos) {
        setError(galleryStatus_, vaultErrorText(listed_videos.error()));
        galleryStatus_->setVisible(true);
        return;
    }
    const auto& videos = listed_videos.value();

    struct Picked {
        int kind{0};
        qlonglong role{0};
    };
    std::vector<Picked> picked;
    if (only_folder_id <= 0) {
        const auto take = [&picked](const int kind, const qlonglong role) {
            if ((kind == 0 && role > 0) || (kind == 1 && role < 0)) {
                picked.push_back(Picked{kind, role});
            }
        };
        if (galleryStack_->currentWidget() == detailsTree_) {
            for (auto* item : detailsTree_->selectedItems()) {
                take(item->data(0, Qt::UserRole + 12).toInt(),
                    item->data(0, Qt::UserRole).toLongLong());
            }
        } else {
            for (auto* item : iconList_->selectedItems()) {
                take(item->data(Qt::UserRole + 12).toInt(),
                    item->data(Qt::UserRole).toLongLong());
            }
        }
    }

    const auto parentOf = [this](const std::int64_t id) {
        for (const auto& folder : folders_) {
            if (folder.id == id) {
                return folder.parent_id;
            }
        }
        return std::int64_t{0};
    };
    const auto inside = [&parentOf](const std::int64_t ancestor, std::int64_t node) {
        for (int guard = 0; guard < 64 && node != 0; ++guard) {
            const auto parent = parentOf(node);
            if (parent == ancestor) {
                return true;
            }
            if (parent == node) {
                return false;
            }
            node = parent;
        }
        return false;
    };

    auto files = std::make_shared<std::vector<core::Vault::PackageItem>>();
    auto directories = std::make_shared<std::vector<std::string>>();
    std::unordered_set<std::string> used;
    QString problem;
    QString suggestion = QStringLiteral("package");
    std::function<bool(std::int64_t, const QString&)> addFolder;
    addFolder = [&](const std::int64_t folderId, const QString& relative) -> bool {
        if (relative.toUtf8().size() > 1024) {
            problem = QStringLiteral("A folder path in this package is too long.");
            return false;
        }
        const auto dir = claimPackagePath(used, relative);
        directories->push_back(dir);
        for (const auto& folder : folders_) {
            if (folder.parent_id != folderId) {
                continue;
            }
            const QString child = QString::fromUtf8(dir.c_str())
                + QLatin1Char('/')
                + packageSegment(QString::fromStdString(folder.name));
            if (!addFolder(folder.id, child)) {
                return false;
            }
        }
        for (const auto& video : videos) {
            if (video.folder_id != folderId) {
                continue;
            }
            const QString filePath = QString::fromUtf8(dir.c_str())
                + QLatin1Char('/')
                + packageSegment(QString::fromStdString(video.display_name));
            if (filePath.toUtf8().size() > 1024) {
                problem = QStringLiteral("A file path in this package is too long.");
                return false;
            }
            core::Vault::PackageItem item;
            item.video_id = video.id;
            item.relative_path = claimPackagePath(used, filePath);
            files->push_back(std::move(item));
        }
        return true;
    };

    if (only_folder_id > 0) {
        QString folderName;
        for (const auto& folder : folders_) {
            if (folder.id == only_folder_id) {
                folderName = QString::fromStdString(folder.name);
                break;
            }
        }
        if (folderName.isEmpty()) {
            setError(galleryStatus_, QStringLiteral("That folder is no longer in the library."));
            galleryStatus_->setVisible(true);
            return;
        }
        suggestion = packageSegment(folderName);
        if (!addFolder(only_folder_id, suggestion)) {
            setError(galleryStatus_, problem);
            galleryStatus_->setVisible(true);
            return;
        }
    } else {
        std::vector<std::int64_t> chosenFolders;
        for (const auto& item : picked) {
            if (item.kind == 1) {
                chosenFolders.push_back(-item.role);
            }
        }
        bool named = false;
        for (const auto folderId : chosenFolders) {
            bool nested = false;
            for (const auto other : chosenFolders) {
                if (other != folderId && inside(other, folderId)) {
                    nested = true;
                    break;
                }
            }
            if (nested) {
                continue;
            }
            QString folderName;
            for (const auto& folder : folders_) {
                if (folder.id == folderId) {
                    folderName = QString::fromStdString(folder.name);
                    break;
                }
            }
            if (folderName.isEmpty()) {
                continue;
            }
            if (!named) {
                suggestion = packageSegment(folderName);
                named = true;
            }
            if (!addFolder(folderId, packageSegment(folderName))) {
                setError(galleryStatus_, problem);
                galleryStatus_->setVisible(true);
                return;
            }
        }
        for (const auto& item : picked) {
            if (item.kind != 0) {
                continue;
            }
            const core::VideoInfo* video = nullptr;
            for (const auto& row : videos) {
                if (row.id == item.role) {
                    video = &row;
                    break;
                }
            }
            if (video == nullptr) {
                continue;
            }
            const QString filePath = packageSegment(QString::fromStdString(video->display_name));
            if (!named) {
                suggestion = filePath;
                const int dot = suggestion.lastIndexOf(QLatin1Char('.'));
                if (dot > 0) {
                    suggestion.truncate(dot);
                }
                named = true;
            }
            core::Vault::PackageItem entry;
            entry.video_id = video->id;
            entry.relative_path = claimPackagePath(used, filePath);
            files->push_back(std::move(entry));
        }
    }

    if (!problem.isEmpty()) {
        setError(galleryStatus_, problem);
        galleryStatus_->setVisible(true);
        return;
    }
    if (files->empty() && directories->empty()) {
        setError(galleryStatus_, QStringLiteral("Select items or a folder to export."));
        galleryStatus_->setVisible(true);
        return;
    }

    PackagePassword prompt = askPackagePassword(this, true);
    if (!prompt.accepted) {
        return;
    }
    QString destination = WindowFilePicker::getSaveFileName(
        this, QStringLiteral("Export package"),
        suggestion + QStringLiteral(".mvpk"),
        QStringLiteral("Mega Vault package (*.mvpk)"));
    if (destination.isEmpty()) {
        return;
    }
    if (!destination.endsWith(QStringLiteral(".mvpk"), Qt::CaseInsensitive)) {
        destination += QStringLiteral(".mvpk");
    }

    batchBusy_ = true;
    batchLabel_ = QStringLiteral("Exporting");
    setError(galleryStatus_, {});
    importButton_->setEnabled(false);
    importFolderButton_->setEnabled(false);
    settingsButton_->setEnabled(false);
    showStatus(QStringLiteral("Exporting package…"), false);
    progressBar_->setRange(0, 1000);
    progressBar_->setValue(0);
    progressBar_->show();
    const auto vault = vault_;
    const auto path = std::make_shared<std::filesystem::path>(pathFromText(destination));
    auto password = std::make_shared<core::Secret>();
    if (auto captured = secretFromQString(prompt.password)) {
        *password = std::move(*captured);
    }
    wipeString(prompt.password);
    if (password->empty()) {
        setError(galleryStatus_, QStringLiteral("The package password is not valid."));
        // Undo the busy state: the batch never started.
        batchBusy_ = false;
        importButton_->setEnabled(true);
        importFolderButton_->setEnabled(true);
        settingsButton_->setEnabled(true);
        progressBar_->hide();
        return;
    }
    const bool compress = prompt.compress;
    QMetaObject::invokeMethod(batchWorker_,
        [worker = batchWorker_, vault, path, password, files, directories, compress] {
            worker->exportPackage(vault, path, password, files, directories, compress);
        },
        Qt::QueuedConnection);
}

void MainWindow::beginImportPackage() {
    if (networkMode_) return;
    if (!vault_ || !vault_->is_unlocked() || batchBusy_) {
        return;
    }
    const QString selected = WindowFilePicker::getOpenFileName(
        this, QStringLiteral("Import package"), {},
        QStringLiteral("Mega Vault package (*.mvpk)"));
    if (selected.isEmpty()) {
        return;
    }
    importPackagePath(selected);
}

bool MainWindow::importPackagePath(const QString& selected) {
    if (!vault_ || !vault_->is_unlocked() || batchBusy_) {
        return false;
    }
    PackagePassword prompt = askPackagePassword(this, false);
    if (!prompt.accepted) {
        return false;
    }
    batchBusy_ = true;
    batchLabel_ = QStringLiteral("Importing");
    setError(galleryStatus_, {});
    importButton_->setEnabled(false);
    importFolderButton_->setEnabled(false);
    settingsButton_->setEnabled(false);
    showStatus(QStringLiteral("Importing package…"), false);
    progressBar_->setRange(0, 1000);
    progressBar_->setValue(0);
    progressBar_->show();
    const auto vault = vault_;
    const auto path = std::make_shared<std::filesystem::path>(pathFromText(selected));
    auto password = std::make_shared<core::Secret>();
    if (auto captured = secretFromQString(prompt.password)) {
        *password = std::move(*captured);
    }
    wipeString(prompt.password);
    if (password->empty()) {
        setError(galleryStatus_, QStringLiteral("The package password is not valid."));
        // Undo the busy state: the batch never started.
        batchBusy_ = false;
        importButton_->setEnabled(true);
        importFolderButton_->setEnabled(true);
        settingsButton_->setEnabled(true);
        progressBar_->hide();
        return false;
    }
    const auto folderId = currentFolderId_;
    QMetaObject::invokeMethod(batchWorker_,
        [worker = batchWorker_, vault, path, password, folderId] {
            worker->importPackage(vault, path, password, folderId);
        },
        Qt::QueuedConnection);
    return true;
}

std::vector<std::int64_t> MainWindow::selectedVideoIds() const {
    std::vector<std::int64_t> ids;
    QList<QTreeWidgetItem*> tree_selection;
    QList<QListWidgetItem*> list_selection;
    if (galleryStack_->currentWidget() == detailsTree_) {
        tree_selection = detailsTree_->selectedItems();
    } else {
        list_selection = iconList_->selectedItems();
    }
    ids.reserve(static_cast<std::size_t>(
        tree_selection.size() + list_selection.size()));
    for (auto* item : tree_selection) {
        if (item->data(0, Qt::UserRole + 12).toInt() != 0) {
            continue;
        }
        const auto id = item->data(0, Qt::UserRole).toLongLong();
        if (id > 0) {
            ids.push_back(id);
        }
    }
    for (auto* item : list_selection) {
        if (item->data(Qt::UserRole + 12).toInt() != 0) {
            continue;
        }
        const auto id = item->data(Qt::UserRole).toLongLong();
        if (id > 0) {
            ids.push_back(id);
        }
    }
    return ids;
}

bool MainWindow::galleryHasFocus() const {
    QWidget* focus = QApplication::focusWidget();
    for (QWidget* widget = focus; widget != nullptr; widget = widget->parentWidget()) {
        if (qobject_cast<QLineEdit*>(widget) != nullptr
            || qobject_cast<QComboBox*>(widget) != nullptr
            || qobject_cast<QAbstractButton*>(widget) != nullptr) {
            return false;
        }
        if (widget == detailsTree_ || widget == iconList_) {
            return true;
        }
    }
    return false;
}

void MainWindow::highlightDropFolder(const std::int64_t folder_id, const bool on) {
    dropHighlight_ = on ? folder_id : -1;
    const QBrush mark(QColor(38, 114, 200, 110));
    if (detailsTree_ != nullptr) {
        for (int index = 0; index < detailsTree_->topLevelItemCount(); ++index) {
            auto* item = detailsTree_->topLevelItem(index);
            const int kind = item->data(0, Qt::UserRole + 12).toInt();
            const auto role = item->data(0, Qt::UserRole).toLongLong();
            const qlonglong id = kind == 1 ? -role : role;
            const bool hit = on && (kind == 1 || kind == 2) && id == folder_id;
            item->setBackground(0, hit ? mark : QBrush());
        }
    }
    if (iconList_ != nullptr) {
        for (int index = 0; index < iconList_->count(); ++index) {
            auto* item = iconList_->item(index);
            const int kind = item->data(Qt::UserRole + 12).toInt();
            const auto role = item->data(Qt::UserRole).toLongLong();
            const qlonglong id = kind == 1 ? -role : role;
            const bool hit = on && (kind == 1 || kind == 2) && id == folder_id;
            item->setBackground(hit ? mark : QBrush());
        }
    }
    if (folderTree_ != nullptr) {
        // The pane uses its own background for "current folder", so restore that
        // rather than clearing to default.
        std::function<void(QTreeWidgetItem*)> paint = [&](QTreeWidgetItem* node) {
            for (int index = 0; index < node->childCount(); ++index) {
                auto* item = node->child(index);
                const auto id = item->data(0, Qt::UserRole).toLongLong();
                const bool hit = on && id == folder_id;
                const bool current = id == currentFolderId_;
                item->setBackground(0, hit ? mark : (current ? QBrush(QColor(38, 114, 200, 70)) : QBrush()));
                paint(item);
            }
        };
        paint(folderTree_->invisibleRootItem());
    }
    if (crumbHost_ != nullptr) {
        const auto buttons = crumbHost_->findChildren<QPushButton*>();
        for (auto* button : buttons) {
            const bool hit = on && button->property("mvpDropFolder").isValid()
                && button->property("mvpDropFolder").toLongLong() == folder_id;
            if (button->property("dropTarget").toBool() == hit) {
                continue;
            }
            // Property plus repolish: the stylesheet is never replaced mid-drag, so the
            // crumb keeps the height the path bar's row was laid out with.
            button->setProperty("dropTarget", hit);
            button->style()->unpolish(button);
            button->style()->polish(button);
            button->update();
        }
    }
}

std::vector<MainWindow::GalleryRow> MainWindow::selectedRows() const {
    std::vector<GalleryRow> rows;
    const auto take = [&rows](const int kind, const qlonglong role) {
        if (kind == 0 && role > 0) {
            rows.emplace_back(0, role);
        } else if (kind == 1 && role < 0) {
            rows.emplace_back(1, role);
        }
    };
    if (galleryStack_ != nullptr && galleryStack_->currentWidget() == detailsTree_) {
        for (auto* item : detailsTree_->selectedItems()) {
            take(item->data(0, Qt::UserRole + 12).toInt(),
                item->data(0, Qt::UserRole).toLongLong());
        }
    } else if (iconList_ != nullptr) {
        for (auto* item : iconList_->selectedItems()) {
            take(item->data(Qt::UserRole + 12).toInt(),
                item->data(Qt::UserRole).toLongLong());
        }
    }
    return rows;
}

void MainWindow::captureDragPayload(const bool from_details) {
    dragPayload_.clear();
    cloudDragPaths_.clear();
    if (networkMode_) {
        if (from_details && detailsTree_ != nullptr) {
            for (auto* item : detailsTree_->selectedItems()) {
                const QString path = item->data(0, kRemotePathRole).toString();
                if (!path.isEmpty()) cloudDragPaths_.append(path);
            }
        } else if (iconList_ != nullptr) {
            for (auto* item : iconList_->selectedItems()) {
                const QString path = item->data(kRemotePathRole).toString();
                if (!path.isEmpty()) cloudDragPaths_.append(path);
            }
        }
        dragPayloadValid_ = !cloudDragPaths_.isEmpty();
        return;
    }
    const auto take = [this](const int kind, const qlonglong role) {
        if (kind == 0 && role > 0) {
            dragPayload_.emplace_back(0, role);
        } else if (kind == 1 && role < 0) {
            dragPayload_.emplace_back(1, role);
        }
    };
    if (from_details) {
        if (detailsTree_ != nullptr) {
            for (auto* item : detailsTree_->selectedItems()) {
                take(item->data(0, Qt::UserRole + 12).toInt(),
                    item->data(0, Qt::UserRole).toLongLong());
            }
        }
    } else if (iconList_ != nullptr) {
        for (auto* item : iconList_->selectedItems()) {
            take(item->data(Qt::UserRole + 12).toInt(),
                item->data(Qt::UserRole).toLongLong());
        }
    }
    dragPayloadValid_ = !dragPayload_.empty();
}

void MainWindow::clearDragPayload() {
    dragPayload_.clear();
    cloudDragPaths_.clear();
    dragPayloadValid_ = false;
}

void MainWindow::moveItemsToFolder(const std::int64_t destination) {
    // What the drag carried, captured in startDrag. The selection can have
    // changed by the time the drop lands, so it is only a fallback. The rows
    // came from this view, which lists the open folder.
    std::vector<GalleryRow> rows = dragPayloadValid_ ? dragPayload_ : selectedRows();
    clearDragPayload();
    (void)moveRowsToFolder(rows, destination, currentFolderId_);
}

bool MainWindow::moveRowsToFolder(const std::vector<GalleryRow>& rows,
    const std::int64_t destination, const std::int64_t sourceFolder) {
    if (!vault_ || !vault_->is_unlocked() || batchBusy_ || rows.empty()) {
        return false;
    }
    std::vector<std::int64_t> videos;
    std::vector<std::int64_t> folders;
    for (const auto& row : rows) {
        if (row.first == 0 && row.second > 0) {
            videos.push_back(row.second);
        } else if (row.first == 1 && row.second < 0) {
            folders.push_back(-row.second);
        }
    }
    if (videos.empty() && folders.empty()) {
        return false;
    }
    auto parentOf = [this](const std::int64_t folder_id, std::int64_t* parent) {
        for (const auto& folder : folders_) {
            if (folder.id == folder_id) {
                *parent = folder.parent_id;
                return true;
            }
        }
        return false;
    };
    auto contains = [this](const std::int64_t ancestor, std::int64_t node) {
        for (int guard = 0; guard < 64 && node != 0; ++guard) {
            if (node == ancestor) {
                return true;
            }
            std::int64_t parent = 0;
            bool found = false;
            for (const auto& folder : folders_) {
                if (folder.id == node) {
                    parent = folder.parent_id;
                    found = true;
                    break;
                }
            }
            if (!found) {
                return false;
            }
            node = parent;
        }
        return false;
    };
    // A file lives in exactly one folder, so a drop back onto the folder it is
    // already in is a no-op rather than an error. The rows came from
    // sourceFolder, so the move only has work to do when that differs.
    const bool videosStay = destination == sourceFolder;
    // Check every folder before touching the vault: one impossible target must
    // not leave a half-applied batch.
    QString problem;
    for (const auto folder_id : folders) {
        if (folder_id == destination || contains(folder_id, destination)) {
            problem = QStringLiteral("A folder can't be moved into itself.");
            break;
        }
    }
    if (!problem.isEmpty()) {
        setError(galleryStatus_, problem);
        galleryStatus_->setVisible(true);
        return false;
    }
    std::vector<GalleryRow> moved;
    moved.reserve(rows.size());
    for (const auto folder_id : folders) {
        std::int64_t parent = -1;
        if (parentOf(folder_id, &parent) && parent == destination) {
            continue;
        }
        auto result = vault_->move_folder(folder_id, destination);
        if (!result) {
            problem = vaultErrorText(result.error());
            continue;
        }
        moved.emplace_back(1, -folder_id);
    }
    for (const auto video_id : videos) {
        if (videosStay) {
            continue;
        }
        auto result = vault_->move_video(video_id, destination);
        if (!result) {
            problem = vaultErrorText(result.error());
            continue;
        }
        moved.emplace_back(0, video_id);
    }
    if (!problem.isEmpty()) {
        setError(galleryStatus_, problem);
        galleryStatus_->setVisible(true);
    } else {
        setError(galleryStatus_, {});
    }
    // Explorer leaves the moved rows selected when the destination is the folder
    // that is on screen; the paint pass re-selects them once the rows exist.
    pendingSelection_ = destination == currentFolderId_ ? moved : std::vector<GalleryRow>{};
    // A cut whose rows just moved by drag or paste has been spent.
    if (problem.isEmpty() && !cutItems_.empty()) {
        for (const auto& row : moved) {
            const bool wasCut = std::any_of(cutItems_.begin(), cutItems_.end(),
                [&row](const GalleryRow& cut) {
                    return cut.first == row.first && cut.second == row.second;
                });
            if (wasCut) {
                clearCut();
                break;
            }
        }
    }
    refreshGallery();
    return problem.isEmpty();
}

void MainWindow::selectGalleryRow(const int kind, const qlonglong role) {
    if (galleryStack_ == nullptr) {
        return;
    }
    if (galleryStack_->currentWidget() == detailsTree_ && detailsTree_ != nullptr) {
        for (int index = 0; index < detailsTree_->topLevelItemCount(); ++index) {
            auto* item = detailsTree_->topLevelItem(index);
            if (item->data(0, Qt::UserRole + 12).toInt() == kind
                && item->data(0, Qt::UserRole).toLongLong() == role) {
                item->setSelected(true);
                return;
            }
        }
        return;
    }
    if (iconList_ == nullptr) {
        return;
    }
    for (int index = 0; index < iconList_->count(); ++index) {
        auto* item = iconList_->item(index);
        if (item->data(Qt::UserRole + 12).toInt() == kind
            && item->data(Qt::UserRole).toLongLong() == role) {
            item->setSelected(true);
            return;
        }
    }
}

void MainWindow::applyPendingSelection() {
    if (galleryStack_ == nullptr) {
        pendingSelection_.clear();
        return;
    }
    if (pendingSelection_.empty()) {
        return;
    }
    const auto rows = pendingSelection_;
    pendingSelection_.clear();
    QAbstractItemView* view = galleryStack_->currentWidget() == detailsTree_
        ? static_cast<QAbstractItemView*>(detailsTree_)
        : static_cast<QAbstractItemView*>(iconList_);
    if (view == nullptr) {
        return;
    }
    view->clearSelection();
    for (const auto& row : rows) {
        selectGalleryRow(row.first, row.second);
    }
    const auto selected = view->selectionModel()->selectedIndexes();
    if (!selected.isEmpty()) {
        view->setCurrentIndex(selected.first());
        view->scrollTo(selected.first());
    }
}

void MainWindow::copySelection(qlonglong clickedId, const QString& clickedPath) {
    if (!vault_ || !vault_->is_unlocked()) return;
    if (networkMode_) {
        bool all = false;
        auto selected = networkSelection(&all);
        // The details view can lose its selection when a popup takes focus.
        // Never interpret that as a request to copy the whole folder.
        if (!clickedPath.isEmpty() && (all || std::none_of(selected.begin(), selected.end(),
                [&](const auto& entry) { return entry.path == clickedPath; }))) {
            selected.clear();
            for (const auto& entry : networkBrowser_->entries())
                if (entry.path == clickedPath) selected.append(entry);
            all = false;
        }
        if (all || selected.isEmpty()) {
            showStatus(tr("Select files or folders to copy."), false);
            return;
        }
        clearCut();
        galleryCache_->copiedRemote = std::move(selected);
        galleryCache_->copySource = networkBrowser_->location();
        cloudState_->copiedVaultKey = cloudState_->vaultKey;
        cloudState_->copiedVaultName = activeNetworkName_;
        galleryCache_->copiedRemoteCut = false;
        showStatus(tr("Ready to copy. Paste into a local or cloud folder."), false);
    } else {
        auto rows = selectedRows();
        if (clickedId && std::none_of(rows.begin(), rows.end(),
                [clickedId](const auto& row) { return row.second == clickedId; }))
            rows = {{clickedId < 0 ? 1 : 0, clickedId}};
        if (rows.empty()) {
            showStatus(tr("Select files or folders to copy."), false);
            return;
        }
        clearCut();
        for (const auto& row : rows) galleryCache_->copiedLocal.append(row.second);
        showStatus(tr("Paste in a connected folder to upload the original files."), false);
    }
}

void MainWindow::pasteCopy(std::int64_t destination, const QString& remotePath) {
    if (!vault_ || !vault_->is_unlocked()) return;
    const auto copiedServer = cloudState_->servers.value(galleryCache_->copySource.id);
    const auto sourceSession = copiedServer.sessions.value(cloudState_->copiedVaultKey);
    const auto copiedKey = cloudState_->copiedVaultKey;
    if (!galleryCache_->copiedRemote.isEmpty() && !copiedKey.isEmpty() && sourceSession.isEmpty()
        && (galleryCache_->copySource.id != activeNetworkId_ || copiedKey != cloudState_->vaultKey)) {
        auto source = galleryCache_->copySource;
        if (!copiedServer.names.contains(copiedKey)) {
            showStatus(tr("The source vault is no longer available."), true);
            return;
        }
        const auto library = vault_;
        const auto revision = cloudState_->unlockGeneration;
        QString account;
        if (!lookupNetworkPassword(source, &account) && !promptNetworkSignIn(source, &account)) return;
        if (library != vault_ || !vault_->is_unlocked() || revision != cloudState_->unlockGeneration) return;
        unlockServerVault(source, account, copiedKey, cloudState_->copiedVaultName,
            [this, source, copiedKey, destination, remotePath](const QString& session) {
                if (galleryCache_->copySource.id != source.id || cloudState_->copiedVaultKey != copiedKey) return;
                pasteCopy(destination, remotePath);
            });
        return;
    }
    if (networkMode_) {
        const auto targetLocation = networkBrowser_->location();
        const QString targetPassword = activeNetworkPassword_;
        const QString targetParent = remotePath.isEmpty() ? activeNetworkPath_ : remotePath;
        const QString destinationLabel = activeNetworkName_ + (targetParent.isEmpty()
            ? QString() : QStringLiteral(" / ") + targetParent);
        if (!galleryCache_->copiedRemote.isEmpty()) {
            const auto source = galleryCache_->copySource;
            NetworkLocation resolved;
            bool found = false;
            for (const auto& location : loadNetworkLocations()) {
                if (location.id != source.id || location.address != source.address
                    || location.username != source.username || location.protocol != source.protocol) continue;
                resolved = location;
                found = true;
                break;
            }
            if (!found) {
                showStatus(tr("The source connection changed. Copy the items again."), true);
                return;
            }
            QString sourcePassword;
            if (!sourceSession.isEmpty() && (source.id != activeNetworkId_ || copiedKey != cloudState_->vaultKey)) {
                sourcePassword = sourceSession;
                resolved.id += "/" + copiedKey;
            } else if (source.id == activeNetworkId_) {
                sourcePassword = activeNetworkPassword_;
            } else if (!lookupNetworkPassword(resolved, &sourcePassword)
                       && !promptNetworkSignIn(resolved, &sourcePassword)) {
                return;
            }
            const bool moving = galleryCache_->copiedRemoteCut;
            const auto copied = galleryCache_->copiedRemote;
            const QString title = copied.size() == 1 ? copied.first().name
                : tr("%1 items").arg(copied.size());
            enqueueCloudTransfer(title, moving ? tr("Move") : tr("Copy"), resolved.name,
                destinationLabel,
                [resolved, sourcePassword, copied, targetLocation, targetPassword, targetParent, moving](
                        const TransferControl& control, const TransferProgressFn& progress) {
                    return copyRemoteEntries(resolved, sourcePassword, copied, targetLocation,
                        targetPassword, targetParent, control, progress, moving);
                });
            if (moving) clearCut();
            return;
        }
        if (!galleryCache_->copiedLocal.isEmpty() || !cutItems_.empty()) {
            QVector<qint64> ids;
            bool moving = false;
            if (!cutItems_.empty()) {
                moving = true;
                for (const auto& row : cutItems_) ids.append(row.second);
            } else {
                ids = galleryCache_->copiedLocal;
            }
            const auto vault = vault_;
            const QString title = ids.size() == 1 ? tr("Local item")
                : tr("%1 local items").arg(ids.size());
            enqueueCloudTransfer(title, moving ? tr("Move") : tr("Upload"), tr("Local vault"),
                destinationLabel,
                [targetLocation, targetPassword, targetParent, vault, ids, moving](
                        const TransferControl& control, const TransferProgressFn& progress) {
                    return uploadRemoteVault(targetLocation, targetPassword, targetParent, vault,
                        ids, control, progress, moving);
                });
            if (moving) clearCut();
            return;
        }
        showStatus(tr("Copy files or folders first."), false);
        return;
    }
    if (galleryCache_->copiedRemote.isEmpty()) {
        showStatus(tr("Paste in a connected vault, or use Cut to move items locally."), false);
        return;
    }
    const auto source = galleryCache_->copySource;
    for (auto location : loadNetworkLocations()) {
        if (location.id != source.id || location.address != source.address ||
            location.username != source.username || location.protocol != source.protocol) continue;
        QString password;
        const auto vault = vault_;
        if (!sourceSession.isEmpty()) {
            password = sourceSession;
        } else if (!lookupNetworkPassword(location, &password) && !promptNetworkSignIn(location, &password)) return;
        if (vault != vault_ || !vault->is_unlocked() || galleryCache_->copiedRemote.isEmpty()) return;
        const bool moving = galleryCache_->copiedRemoteCut;
        const auto copied = galleryCache_->copiedRemote;
        importFromShare(copied, destination, location, password, moving);
        if (moving) clearCut();
        return;
    }
    showStatus(tr("The source connection changed. Copy the items again."), true);
}

void MainWindow::cutSelection() {
    if (networkMode_) {
        bool all = false;
        auto selected = networkSelection(&all);
        if (all || selected.isEmpty()) {
            showStatus(QStringLiteral("Select files or folders, then press Ctrl+X."), false);
            return;
        }
        clearCut();
        galleryCache_->copiedRemote = std::move(selected);
        galleryCache_->copySource = networkBrowser_->location();
        cloudState_->copiedVaultKey = cloudState_->vaultKey;
        cloudState_->copiedVaultName = activeNetworkName_;
        galleryCache_->copiedRemoteCut = true;
        applyCutDimming();
        showStatus(tr("Cut %1 item(s). Ctrl+V moves them; Escape cancels.")
            .arg(galleryCache_->copiedRemote.size()), false);
        return;
    }
    const auto rows = selectedRows();
    if (rows.empty()) {
        showStatus(QStringLiteral("Select files or folders, then press Ctrl+X."), false);
        return;
    }
    clearCut();
    cutItems_ = rows;
    cutFolderId_ = currentFolderId_;
    applyCutDimming();
    showStatus(QStringLiteral("Cut %1 item%2. Ctrl+V moves here, Escape cancels.")
        .arg(rows.size())
        .arg(rows.size() == 1 ? QString() : QStringLiteral("s")), false);
}

void MainWindow::pasteCutSelection() {
    if (networkMode_ || !galleryCache_->copiedRemote.isEmpty() || !galleryCache_->copiedLocal.isEmpty()) {
        pasteCopy(currentFolderId_, activeNetworkPath_);
        return;
    }
    if (cutItems_.empty()) {
        showStatus(QStringLiteral("Nothing is cut. Select items and press Ctrl+X first."), false);
        return;
    }
    if (!vault_ || !vault_->is_unlocked() || batchBusy_) {
        return;
    }
    const auto rows = cutItems_;
    if (moveRowsToFolder(rows, currentFolderId_, cutFolderId_)) {
        clearCut();
    }
}

void MainWindow::clearCut() {
    galleryCache_->copiedLocal.clear();
    galleryCache_->copiedRemote.clear();
    galleryCache_->copySource = {};
    galleryCache_->copiedRemoteCut = false;
    cutItems_.clear();
    cutFolderId_ = 0;
    applyCutDimming();
}

void MainWindow::applyCutDimming() {
    const auto isCut = [this](const int kind, const qlonglong role) {
        for (const auto& row : cutItems_) {
            if (row.first == kind && row.second == role) {
                return true;
            }
        }
        return false;
    };
    const QBrush dim(QColor(142, 142, 147));
    const auto cloudCut = [this](const QString& path) {
        if (!networkMode_ || !galleryCache_->copiedRemoteCut || path.isEmpty()) return false;
        for (const auto& entry : galleryCache_->copiedRemote)
            if (entry.path == path) return true;
        return false;
    };
    if (detailsTree_ != nullptr) {
        for (int index = 0; index < detailsTree_->topLevelItemCount(); ++index) {
            auto* item = detailsTree_->topLevelItem(index);
            const bool cut = isCut(item->data(0, Qt::UserRole + 12).toInt(),
                item->data(0, Qt::UserRole).toLongLong())
                || cloudCut(item->data(0, kRemotePathRole).toString());
            for (int column = 0; column < detailsTree_->columnCount(); ++column) {
                item->setForeground(column, cut ? dim : QBrush());
            }
        }
    }
    if (iconList_ != nullptr) {
        for (int index = 0; index < iconList_->count(); ++index) {
            auto* item = iconList_->item(index);
            const bool cut = isCut(item->data(Qt::UserRole + 12).toInt(),
                item->data(Qt::UserRole).toLongLong())
                || cloudCut(item->data(kRemotePathRole).toString());
            item->setData(kCutDimRole, cut);
        }
    }
}

void MainWindow::goUpFolder() {
    if (networkMode_) {
        if (activeNetworkPath_.isEmpty() && !cloudState_->vaultKey.isEmpty()) openNetworkById(activeNetworkId_);
        else if (activeNetworkPath_.isEmpty()) openFolder(0);
        else openNetworkFolder(activeNetworkPath_.left(std::max(0, activeNetworkPath_.lastIndexOf('/'))));
        return;
    }
    if (currentFolderId_ == 0) {
        return;
    }
    std::int64_t parent = 0;
    for (const auto& folder : folders_) {
        if (folder.id == currentFolderId_) {
            parent = folder.parent_id;
            break;
        }
    }
    openFolder(parent);
}

void MainWindow::rebuildFolderTree() {
    if (folderTree_ == nullptr || folderPane_ == nullptr) {
        return;
    }
    const bool unlocked = vault_ && vault_->is_unlocked();
    const QSignalBlocker blocker(folderTree_);
    folderTree_->clear();
    folderPane_->setVisible(unlocked);
    if (!unlocked) {
        layoutLibraryChrome();
        return;
    }
    // The path down to the open folder always stays expanded, as in Explorer.
    expandedFolders_.insert(0);
    for (std::int64_t id = currentFolderId_; id != 0; ) {
        expandedFolders_.insert(id);
        std::int64_t parent = 0;
        bool found = false;
        for (const auto& folder : folders_) {
            if (folder.id == id) {
                parent = folder.parent_id;
                found = true;
                break;
            }
        }
        if (!found) {
            break;
        }
        id = parent;
    }
    auto* root = new QTreeWidgetItem(folderTree_);
    root->setText(0, QStringLiteral("Vault"));
    root->setIcon(0, QIcon(folderPixmap()));
    root->setData(0, Qt::UserRole, static_cast<qlonglong>(0));
    root->setToolTip(0, QStringLiteral("Vault"));
    std::function<void(QTreeWidgetItem*, std::int64_t)> fill =
        [this, &fill](QTreeWidgetItem* parentItem, const std::int64_t parentId) {
        std::vector<const core::FolderInfo*> children;
        for (const auto& folder : folders_) {
            if (folder.parent_id == parentId) {
                children.push_back(&folder);
            }
        }
        std::sort(children.begin(), children.end(),
            [](const core::FolderInfo* left, const core::FolderInfo* right) {
                return QString::fromStdString(left->name)
                    .compare(QString::fromStdString(right->name), Qt::CaseInsensitive) < 0;
            });
        for (const auto* folder : children) {
            auto* item = new QTreeWidgetItem(parentItem);
            const QString name = QString::fromStdString(folder->name);
            item->setText(0, name);
            item->setIcon(0, QIcon(folderPixmap()));
            item->setToolTip(0, name);
            item->setData(0, Qt::UserRole, static_cast<qlonglong>(folder->id));
            fill(item, folder->id);
            item->setExpanded(expandedFolders_.count(folder->id) != 0);
        }
    };
    fill(root, 0);
    root->setExpanded(expandedFolders_.count(0) != 0);
    QTreeWidgetItem* open = root;
    if (currentFolderId_ != 0) {
        std::function<QTreeWidgetItem*(QTreeWidgetItem*)> find =
            [this, &find](QTreeWidgetItem* node) -> QTreeWidgetItem* {
            for (int index = 0; index < node->childCount(); ++index) {
                auto* child = node->child(index);
                if (child->data(0, Qt::UserRole).toLongLong() == currentFolderId_) {
                    return child;
                }
                if (auto* hit = find(child)) {
                    return hit;
                }
            }
            return nullptr;
        };
        if (auto* hit = find(root)) {
            open = hit;
        }
    }
    if (networkMode_) {
        layoutLibraryChrome();
        return;
    }
    QColor selectedColor = accentColor();
    selectedColor.setAlpha(70);
    const QBrush mark(selectedColor);
    for (auto* item : {root, open}) {
        if (item != nullptr && item->data(0, Qt::UserRole).toLongLong() == currentFolderId_) {
            item->setBackground(0, mark);
        }
    }
    if (open != nullptr) {
        QFont font = open->font(0);
        font.setBold(true);
        open->setFont(0, font);
        folderTree_->scrollToItem(open, QAbstractItemView::PositionAtCenter);
    }
    layoutLibraryChrome();
}

void MainWindow::setFolderPaneCollapsed(const bool collapsed) {
    folderPaneCollapsed_ = collapsed;
    if (folderTree_ != nullptr) {
        folderTree_->setVisible(!collapsed);
    }
    if (folderPaneLabel_ != nullptr) {
        folderPaneLabel_->setVisible(!collapsed);
    }
    if (folderPaneToggle_ != nullptr) {
        folderPaneToggle_->setIcon(icons::lucide(
            collapsed ? QStringLiteral("chevron-right") : QStringLiteral("chevron-left")));
        folderPaneToggle_->setToolTip(collapsed
            ? QStringLiteral("Show the folder pane")
            : QStringLiteral("Collapse the folder pane"));
    }
    layoutLibraryChrome();
}

bool MainWindow::handleExplorerDrag(QObject* watched, QEvent* event) {
    if (networkPanel_ && (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove
            || event->type() == QEvent::Drop)) {
        auto* list = networkPanel_->findChild<QListWidget*>("networkList");
        if (list && watched == list->viewport()) {
            auto* drop = static_cast<QDropEvent*>(event);
            auto* item = list->itemAt(drop->pos());
            const bool internal = drop->source() == iconList_ || drop->source() == detailsTree_;
            const bool outside = drop->mimeData()->hasUrls();
            const auto folder = drop->mimeData()->data(kFolderDragMime);
            if (!vault_ || !vault_->is_unlocked() || (!internal && !outside && folder.isEmpty())) return false;
            if (event->type() != QEvent::DragEnter && (!item || item->data(Qt::UserRole+4).toString().isEmpty())) {
                drop->ignore();
                return true;
            }
            drop->setDropAction(Qt::CopyAction);
            drop->accept();
            if (event->type() != QEvent::Drop) return true;
            const auto id = item->data(Qt::UserRole).toString();
            const auto key = item->data(Qt::UserRole+4).toString();
            const auto server = cloudState_->servers.value(id);
            if (!server.names.contains(key)) return true;
            QStringList files;
            QVector<qint64> ids;
            QVector<RemoteEntry> entries;
            if (internal && networkMode_) {
                if (activeNetworkId_ == id && cloudState_->vaultKey == key && activeNetworkPath_.isEmpty()) {
                    showStatus(tr("These items are already in this vault’s root folder."), false);
                    return true;
                }
                for (const auto& entry : networkBrowser_->entries())
                    if (cloudDragPaths_.contains(entry.path)) entries.append(entry);
            } else if (internal) {
                for (const auto& row : dragPayloadValid_ ? dragPayload_ : selectedRows()) ids.append(row.second);
            } else if (!folder.isEmpty()) {
                bool valid = false;
                const auto folderId = folder.toLongLong(&valid);
                if (valid && folderId > 0) ids.append(-folderId);
            } else {
                for (const auto& url : drop->mimeData()->urls())
                    if (url.isLocalFile()) files.append(url.toLocalFile());
            }
            if (files.isEmpty() && ids.isEmpty() && entries.isEmpty()) return true;
            const auto source = networkBrowser_->location();
            const auto fromPassword = activeNetworkPassword_;
            const auto fromLabel = activeNetworkName_;
            const auto sourceKey = cloudState_->vaultKey;
            const auto library = vault_;
            const auto upload = [this, server, key, files, ids, entries, source, fromPassword, fromLabel, sourceKey, library](const QString& session) {
                const auto target = server.location;
                const auto name = server.names.value(key);
                if (!entries.isEmpty()) {
                    auto origin = source;
                    if (sourceKey != key) origin.id += "/" + sourceKey;
                    enqueueCloudTransfer(entries.size() == 1 ? entries.first().name : tr("%1 items").arg(entries.size()),
                        tr("Copy"), fromLabel, name, [origin, fromPassword, entries, target, session](
                                const TransferControl& control, const TransferProgressFn& progress) {
                            return copyRemoteEntries(origin, fromPassword, entries, target, session, {}, control, progress, false);
                        });
                } else if (!ids.isEmpty()) {
                    enqueueCloudTransfer(tr("%1 local items").arg(ids.size()), tr("Upload"), tr("Local vault"), name,
                        [target, session, library, ids](const TransferControl& control, const TransferProgressFn& progress) {
                            return uploadRemoteVault(target, session, {}, library, ids, control, progress, false);
                        });
                } else {
                    enqueueCloudTransfer(files.size() == 1 ? QFileInfo(files.first()).fileName() : tr("%1 files").arg(files.size()),
                        tr("Upload"), tr("Windows"), name, [target, session, files](
                                const TransferControl& control, const TransferProgressFn& progress) {
                            return uploadRemotePaths(target, session, {}, files, {}, control, progress);
                        });
                }
            };
            if (server.sessions.contains(key)) upload(server.sessions.value(key));
            else {
                auto location = server.location;
                QString account;
                if (lookupNetworkPassword(location, &account) || promptNetworkSignIn(location, &account))
                    unlockServerVault(location, account, key, server.names.value(key), upload);
            }
            return true;
        }
    }
    const bool on_details = detailsTree_ != nullptr
        && (watched == detailsTree_ || watched == detailsTree_->viewport());
    const bool on_icons = iconList_ != nullptr
        && (watched == iconList_ || watched == iconList_->viewport());
    auto* crumb = qobject_cast<QPushButton*>(watched);
    const bool on_crumb = crumb != nullptr && crumb->property("mvpDropFolder").isValid();
    const bool on_tree = folderTree_ != nullptr
        && (watched == folderTree_ || watched == folderTree_->viewport());
    QTabBar* explorerTabs = explorer_ != nullptr ? explorer_->tabBar() : nullptr;
    const bool on_tabs = explorerTabs != nullptr
        && (watched == explorerTabs || watched == explorerTabs->parentWidget()
            || watched == explorerCaption_);
    if (!on_details && !on_icons && !on_crumb && !on_tree && !on_tabs) {
        return false;
    }
    if (event->type() == QEvent::DragLeave) {
        if (dragExpandTimer_ != nullptr) {
            dragExpandTimer_->stop();
            dragExpandFolder_ = 0;
        }
        highlightDropFolder(0, false);
        return false;
    }
    if (event->type() != QEvent::DragEnter && event->type() != QEvent::DragMove
        && event->type() != QEvent::Drop) {
        return false;
    }
    auto* drop = static_cast<QDropEvent*>(event);
    const bool internal = drop->source() == detailsTree_ || drop->source() == iconList_;
    const bool external = drop->mimeData()->hasUrls();
    const QByteArray folderMime = drop->mimeData()->data(QString::fromLatin1(kFolderDragMime));
    const bool folderDrag = !folderMime.isEmpty();
    if (!internal && !external && !folderDrag) {
        return false;
    }
    if (on_tabs) {
        // Dropping a folder row on the tab strip opens it in a fresh tab, like
        // a browser. Nothing moves, so the drop action is Copy.
        std::int64_t folderId = -1;
        if (internal && networkMode_) {
            const auto& entries = networkBrowser_->entries();
            const auto folder = std::find_if(entries.cbegin(), entries.cend(), [this](const auto& entry) {
                return entry.directory && cloudDragPaths_.contains(entry.path);
            });
            if (folder == entries.cend()) {
                drop->ignore();
                return true;
            }
            drop->setDropAction(Qt::CopyAction);
            drop->accept();
            if (event->type() == QEvent::Drop) {
                const auto path = folder->path;
                clearDragPayload();
                explorer_->openPlaceInNewTab({currentFolderId_, vaultNavigationId(), path, activeNetworkName_});
            }
            return true;
        }
        if (internal && explorer_ != nullptr) {
            const auto rows = dragPayloadValid_ ? dragPayload_ : selectedRows();
            for (const auto& row : rows) {
                if (row.first == 1 && row.second < 0) {
                    folderId = -row.second;
                    break;
                }
                if (row.first == 2 && row.second > 0) {
                    folderId = row.second;
                    break;
                }
            }
        } else if (folderDrag) {
            bool ok = false;
            const auto parsed = folderMime.toLongLong(&ok);
            if (ok) {
                folderId = parsed;
            }
        }
        if (folderId < 0 || explorer_ == nullptr) {
            drop->ignore();
            return true;
        }
        drop->setDropAction(Qt::CopyAction);
        drop->accept();
        if (event->type() == QEvent::Drop) {
            clearDragPayload();
            explorer_->openInNewTab(folderId);
        }
        return true;
    }
    if (networkMode_) {
        if (cloudState_->showingVaults) {
            drop->ignore();
            return true;
        }
        if (on_tree && (drop->source() == iconList_ || drop->source() == detailsTree_) && !cloudDragPaths_.isEmpty()) {
            auto* target = folderTree_->itemAt(folderTree_->viewport()->mapFromGlobal(QCursor::pos()));
            if (!target || !target->data(0, Qt::UserRole).isValid()) {
                drop->ignore();
                return true;
            }
            const auto destination = target->data(0, Qt::UserRole).toLongLong();
            if (destination < 0 || !vault_ || !vault_->is_unlocked()) {
                drop->ignore();
                return true;
            }
            drop->setDropAction(Qt::CopyAction);
            drop->accept();
            if (event->type() == QEvent::Drop) {
                QVector<RemoteEntry> selected;
                for (const auto& entry : networkBrowser_->entries())
                    if (cloudDragPaths_.contains(entry.path)) selected.append(entry);
                if (!selected.isEmpty())
                    importFromShare(selected, destination, networkBrowser_->location(), activeNetworkPassword_);
            }
            return true;
        }
        if (!on_icons && !on_details) {
            drop->ignore();
            return true;
        }
        if (event->type() == QEvent::Drop) {
            if (external) {
                dropEvent(drop);
                return true;
            }
            if (internal && !cloudDragPaths_.isEmpty()) {
                QAbstractItemView* view = on_details
                    ? static_cast<QAbstractItemView*>(detailsTree_)
                    : static_cast<QAbstractItemView*>(iconList_);
                const QModelIndex target = view->indexAt(view->viewport()->mapFromGlobal(QCursor::pos()));
                QString destination = activeNetworkPath_;
                if (target.isValid() && target.data(Qt::UserRole + 12).toInt() == kKindRemoteFolder)
                    destination = target.data(kRemotePathRole).toString();
                const QStringList dragged = cloudDragPaths_;
                cloudDragPaths_.clear();
                // Rebuild from the captured paths only (the selection may have moved).
                QVector<RemoteEntry> selected;
                for (const auto& entry : networkBrowser_->entries())
                    if (dragged.contains(entry.path)) selected.append(entry);
                const bool copyOnly = (QApplication::keyboardModifiers() & Qt::ControlModifier) != 0;
                const bool moving = !copyOnly;
                if (!selected.isEmpty() && moving && destination == activeNetworkPath_) {
                    drop->setDropAction(Qt::IgnoreAction);
                    drop->ignore();
                    return true;
                }
                if (!selected.isEmpty()) {
                    const auto location = networkBrowser_->location();
                    const QString password = activeNetworkPassword_;
                    const QString title = selected.size() == 1 ? selected.first().name
                        : tr("%1 items").arg(selected.size());
                    const QString destinationLabel = activeNetworkName_ + (destination.isEmpty()
                        ? QString() : QStringLiteral(" / ") + destination);
                    enqueueCloudTransfer(title, moving ? tr("Move") : tr("Copy"),
                        activeNetworkName_, destinationLabel,
                        [location, password, selected, destination, moving](
                                const TransferControl& control, const TransferProgressFn& progress) {
                            return copyRemoteEntries(location, password, selected, location, password,
                                destination, control, progress, moving);
                        });
                }
                drop->setDropAction(Qt::TargetMoveAction);
                drop->accept();
                return true;
            }
            drop->ignore();
            return true;
        }
        if (internal && !cloudDragPaths_.isEmpty()) {
            drop->setDropAction(Qt::MoveAction);
            drop->accept();
        } else if (external && !batchBusy_) {
            drop->setDropAction(Qt::CopyAction);
            drop->accept();
        } else {
            drop->ignore();
        }
        return true;
    }
    if (folderDrag) {
        // Sidebar folder drags only target the tab strip.
        drop->ignore();
        return true;
    }

    const auto rejectRemoteDrop = [this, event, drop] {
        highlightDropFolder(0, false);
        drop->ignore();
        if (event->type() == QEvent::Drop) {
            setError(galleryStatus_, QStringLiteral(
                "Shared libraries are read-only. Open one to copy files from it."));
            galleryStatus_->setVisible(true);
        }
        return true;
    };

    std::int64_t destination = currentFolderId_;
    bool on_folder = false;
    QTreeWidgetItem* treeTarget = nullptr;
    // Drop events normally reach the viewport, where drop->pos() is already
    // viewport-relative. Mapping from the view again shifted the hit test by the
    // header/frame height, so a tree with a header only hit rows near the top:
    // drops worked in the icon views and stopped working after a view switch.
    // The cursor's own position is correct no matter which widget got the event.
    const auto cursorIn = [](const QWidget* viewport) {
        return viewport->mapFromGlobal(QCursor::pos());
    };
    if (on_tree) {
        treeTarget = folderTree_->itemAt(cursorIn(folderTree_->viewport()));
        if (treeTarget == nullptr) {
            // Empty pane space is not a destination; only rows are.
            highlightDropFolder(0, false);
            drop->ignore();
            return true;
        }
        destination = treeTarget->data(0, Qt::UserRole).toLongLong();
        on_folder = true;
    } else if (on_crumb) {
        destination = crumb->property("mvpDropFolder").toLongLong();
        on_folder = true;
    } else if (on_details) {
        auto* item = detailsTree_->itemAt(cursorIn(detailsTree_->viewport()));
        if (item != nullptr) {
            const int kind = item->data(0, Qt::UserRole + 12).toInt();
            const auto role = item->data(0, Qt::UserRole).toLongLong();
            if (isSharedLibrary(kind)) {
                return rejectRemoteDrop();
            }
            if (kind == 1) {
                destination = -role;
                on_folder = true;
            } else if (kind == 2) {
                destination = role;
                on_folder = true;
            }
        }
    } else {
        auto* item = iconList_->itemAt(cursorIn(iconList_->viewport()));
        if (item != nullptr) {
            const int kind = item->data(Qt::UserRole + 12).toInt();
            const auto role = item->data(Qt::UserRole).toLongLong();
            if (isSharedLibrary(kind)) {
                return rejectRemoteDrop();
            }
            if (kind == 1) {
                destination = -role;
                on_folder = true;
            } else if (kind == 2) {
                destination = role;
                on_folder = true;
            }
        }
    }

    // Empty gallery space is a destination too: it means the current folder,
    // which is a no-op for rows that already live here.
    // TargetMoveAction keeps the gallery rows in place. A plain MoveAction makes
    // Qt delete the dragged rows after the drop, which fights the refresh.
    drop->setDropAction(internal ? Qt::TargetMoveAction : Qt::CopyAction);
    if (event->type() != QEvent::Drop) {
        highlightDropFolder(on_folder ? destination : -1, on_folder);
        // Hovering a closed folder in the pane opens it after a moment.
        if (dragExpandTimer_ != nullptr) {
            const bool closedTarget = on_tree && treeTarget != nullptr
                && !treeTarget->isExpanded() && treeTarget->childCount() > 0;
            if (closedTarget) {
                const auto expand_id = treeTarget->data(0, Qt::UserRole).toLongLong();
                if (dragExpandFolder_ != expand_id || !dragExpandTimer_->isActive()) {
                    dragExpandFolder_ = expand_id;
                    dragExpandTimer_->start(700);
                }
            } else {
                dragExpandTimer_->stop();
                dragExpandFolder_ = 0;
            }
        }
        drop->accept();
        return true;
    }

    if (dragExpandTimer_ != nullptr) {
        dragExpandTimer_->stop();
        dragExpandFolder_ = 0;
    }
    highlightDropFolder(0, false);
    if (internal) {
        moveItemsToFolder(destination);
    } else {
        std::vector<std::filesystem::path> sources;
        const auto urls = drop->mimeData()->urls();
        for (const auto& url : urls) {
            if (url.isLocalFile()) {
                sources.push_back(pathFromText(url.toLocalFile()));
            }
        }
        if (!sources.empty()) {
            beginImportTree(std::move(sources), destination);
        }
    }
    drop->accept();
    return true;
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event) {
    if (networkMode_ && !batchBusy_ && event->mimeData()->hasUrls()) {
        event->setDropAction(Qt::CopyAction);
        event->accept();
        return;
    }
    if (vault_ && vault_->is_unlocked() && event->mimeData()->hasUrls()) {
        const auto urls = event->mimeData()->urls();
        for (const auto& url : urls) {
            if (url.isLocalFile()) {
                event->acceptProposedAction();
                return;
            }
        }
    }
    QMainWindow::dragEnterEvent(event);
}

void MainWindow::dropEvent(QDropEvent* event) {
    if (networkMode_) {
        if (cloudState_->showingVaults) { event->ignore(); return; }
        QStringList paths;
        for (const auto& url : event->mimeData()->urls())
            if (url.isLocalFile()) paths.append(url.toLocalFile());
        if (paths.isEmpty() || batchBusy_) { event->ignore(); return; }
        event->setDropAction(Qt::CopyAction);
        event->accept();
        networkTransfer(6, paths);
        return;
    }
    std::vector<std::filesystem::path> sources;
    const auto urls = event->mimeData()->urls();
    for (const auto& url : urls) {
        if (url.isLocalFile()) {
            sources.push_back(pathFromText(url.toLocalFile()));
        }
    }
    if (!sources.empty()) {
        event->acceptProposedAction();
        beginImportTree(std::move(sources), currentFolderId_);
        return;
    }
    QMainWindow::dropEvent(event);
}

void MainWindow::openFolder(const std::int64_t folder_id) {
    if (pluginFolder_) return;
    if (explorer_) explorer_->visit(std::max<std::int64_t>(0, folder_id));
    if (networkMode_) {
        leaveNetworkMode();
        tagFilterButton_->setSelectedTags({});
        searchTimer_->stop();
    } else ++cloudState_->unlockGeneration;
    currentFolderId_ = folder_id < 0 ? 0 : folder_id;
    refreshGallery();
}

bool MainWindow::promptNetworkSignIn(NetworkLocation& location, QString* password) {
    QString seeded;
    lookupNetworkPassword(location, &seeded);
    NetworkLocationDialog dialog(NetworkLocationDialog::Mode::SignIn, location, seeded, this);
    if (!dialog.run()) return false;
    location = dialog.location();
    *password = dialog.password();
    setNetworkSessionPassword(location.id, *password);
    auto saved = loadNetworkLocations();
    bool changed = false;
    for (auto& entry : saved) {
        if (entry.id != location.id) continue;
        entry.username = location.username;
        entry.remember = location.remember;
        entry.allowSelfSigned = location.allowSelfSigned;
        changed = true;
        break;
    }
    if (changed) saveNetworkLocations(saved);
    if (networkPanel_ != nullptr) networkPanel_->reload();
    return true;
}

void MainWindow::unlockServerVault(const NetworkLocation& location, const QString& account,
    const QString& key, const QString& name, std::function<void(QString)> onUnlocked, const QString& message) {
    if (!vault_ || !vault_->is_unlocked()) return;
    const auto generation = cloudState_->unlockGeneration;
    if (!cloudState_->servers.value(location.id).encrypted.contains(key)) {
        showNotice(tr("This server still uses readable file storage. Upgrade and migrate it before opening this vault."));
        return;
    }
    InWindowSheet prompt(this);
    prompt.setTitle(tr("Unlock %1").arg(name));
    prompt.setMessage(message.isEmpty() ? tr("Your encryption password stays on this device. For a migrated vault, use the new key in Documents → Mega Vault Recovery.") : message, !message.isEmpty());
    auto* input = prompt.addTextEntry(QLineEdit::Password, {}, tr("Local encryption password"));
    input->setMaxLength(512);
    prompt.addButton(tr("Cancel"), 0, false);
    prompt.addButton(tr("Unlock"), 1, true);
    if (prompt.run() != 1 || input->text().isEmpty() || generation != cloudState_->unlockGeneration) return;
    auto secret = input->text().toUtf8();
    input->clear();
    if (secret == account.toUtf8() || secret.size() < 8) {
        secret.fill(0);
        showNotice(tr("Use a separate encryption password of at least eight characters. The account password is known to the server."));
        return;
    }
    auto* watcher = new QFutureWatcher<RemoteListing>(this);
    showStatus(tr("Unlocking %1…").arg(name), false);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, location, generation, key, name, account, onUnlocked] {
        const auto result = watcher->result();
        watcher->deleteLater();
        if (generation != cloudState_->unlockGeneration || !vault_ || !vault_->is_unlocked()) {
            revokeVaultSession(location, result.vaultSession);
            return;
        }
        showStatus({}, false);
        if (result.nativeObjects && result.vaultSession.isEmpty()) {
            InWindowSheet init(this);
            init.setTitle(tr("Create encrypted vault"));
            init.setMessage(tr("Only continue for a new empty vault. Choose a new password you have never used on the server. Save it offline. The server cannot reset this password."));
            auto* first = init.addTextEntry(QLineEdit::Password, {}, tr("New encryption password"));
            auto* second = init.addTextEntry(QLineEdit::Password, {}, tr("Repeat password"));
            init.addButton(tr("Cancel"),0,false);
            init.addButton(tr("Create"),1,true);
            if (init.run()!=1 || generation!=cloudState_->unlockGeneration || first->text().size()<12
                || first->text()!=second->text() || first->text()==account) {
                showStatus(tr("Creation canceled. Use matching passwords of at least 12 characters."),true);
                return;
            }
            auto keyBytes=first->text().toUtf8();
            first->clear();
            second->clear();
            auto* started=new QFutureWatcher<RemoteListing>(this);
            connect(started,&QFutureWatcherBase::finished,this,[this,started,location,generation,key,onUnlocked] {
                const auto opened=started->result();
                started->deleteLater();
                if (generation!=cloudState_->unlockGeneration || !vault_ || !vault_->is_unlocked()) {
                    revokeVaultSession(location,opened.vaultSession);
                    return;
                }
                if (!opened.vaultSession.startsWith("mvp-local.")) {
                    showNotice(opened.error);
                    return;
                }
                cloudState_->servers[location.id].sessions.insert(key,opened.vaultSession);
                updateVaultList(location.id);
                onUnlocked(opened.vaultSession);
            });
            started->setFuture(QtConcurrent::run([location,account,key,keyBytes] {
                return openNativeCloud(location,account,key,keyBytes,true);
            }));
            return;
        }
        if (!result.error.isEmpty() || !result.vaultSession.startsWith("mvp-local.")) {
            if (result.authRequired) {
                unlockServerVault(location, account, key, name, onUnlocked, tr("Incorrect vault password. Try again."));
            } else {
                showNotice(result.error.isEmpty() ? tr("The server could not unlock this vault.") : result.error);
            }
            return;
        }
        cloudState_->servers[location.id].sessions.insert(key, result.vaultSession);
        updateVaultList(location.id);
        onUnlocked(result.vaultSession);
    });
    watcher->setFuture(QtConcurrent::run([location, account, key, secret] {
        return openNativeCloud(location, account, key, secret);
    }));
    secret.fill(0);
}

QString MainWindow::vaultNavigationId() const {
    return cloudState_->vaultKey.isEmpty() ? activeNetworkId_
        : activeNetworkId_ + QLatin1Char('/') + cloudState_->vaultKey;
}

void MainWindow::updateVaultList(const QString& server) {
    const auto it = cloudState_->servers.constFind(server);
    if (it == cloudState_->servers.cend()) return;
    QSet<QString> opened;
    for (auto session = it->sessions.begin(); session != it->sessions.end(); ++session)
        opened.insert(session.key());
    networkPanel_->setVaults(server, it->names, opened, it->owner);
    if (networkMode_) networkPanel_->selectVault(activeNetworkId_, cloudState_->vaultKey);
}

void MainWindow::clearCloudSessions() {
    ++cloudState_->unlockGeneration;
    for (const auto& server : cloudState_->servers)
        for (const auto& session : server.sessions) revokeVaultSession(server.location, session);
    cloudState_->servers.clear();
    cloudState_->memory.clear();
    cloudState_->memoryOrder.clear();
    if (networkPanel_) networkPanel_->clearVaults();
}

void MainWindow::lockCloudVault(const QString& id, const QString& key) {
    auto server = cloudState_->servers.find(id);
    if (server == cloudState_->servers.end() || !server->sessions.contains(key)) return;
    const bool active = activeNetworkId_ == id && cloudState_->vaultKey == key;
    if (active && !closeText()) return;
    const auto owner = id + "/" + key;
    if (musicWindow_ && musicWindow_->property("vaultOwner").toString() == owner) musicWindow_->close();
    if (playerWindow_ && playerWindow_->property("vaultOwner").toString() == owner) playerWindow_->close();
    if (pdfWindow_ && pdfWindow_->property("vaultOwner").toString() == owner) pdfWindow_->close();
    if (recordWindow_ && recordWindow_->property("vaultOwner").toString() == owner) {
        closeRecord();
        if (recordWindow_) return;
    }
    for (auto& job : transfers_) {
        if (!job.vaults.contains(owner)) continue;
        if (job.stop) job.stop->store(true);
        if (job.paused) job.paused->store(false);
        if (job.state == TransferJob::Waiting) job.state = TransferJob::Canceled;
        job.run = {};
        job.onDone = {};
    }
    scheduleTransfersRefresh();
    ++cloudState_->unlockGeneration;
    const auto name = server->names.value(key);
    revokeVaultSession(server->location, server->sessions.take(key));
    if (galleryCache_->copySource.id == id && cloudState_->copiedVaultKey == key) clearCut();
    cloudState_->memory.clear();
    cloudState_->memoryOrder.clear();
    if (active) {
        leaveNetworkMode();
        currentFolderId_ = 0;
        refreshGallery();
    }
    updateVaultList(id);
    showStatus(tr("%1 locked").arg(name), false);
}

void MainWindow::openCloudVault(const QString& id, const QString& key, const QString& path, bool record) {
    if (!vault_ || !vault_->is_unlocked() || key.isEmpty()) return;
    const auto server = cloudState_->servers.value(id);
    if (!server.names.contains(key)) {
        openNetworkById(id);
        return;
    }
    const auto location = server.location;
    const auto name = server.names.value(key);
    if (networkMode_ && cloudState_->vaultKey.isEmpty() && activeNetworkId_ == id && networkBrowser_->loading())
        leaveNetworkMode();
    const auto generation = ++cloudState_->unlockGeneration;
    const auto enter = [this, id, key, name, location, path, record, generation](const QString& session) {
        if (generation != cloudState_->unlockGeneration || !vault_ || !vault_->is_unlocked()) return;
        if (record && explorer_) explorer_->visitRemote(id + "/" + key, path);
        if (networkMode_) leaveNetworkMode();
        cloudState_->servers[id].sessions.insert(key, session);
        networkMode_ = true;
        activeNetworkId_ = id;
        activeNetworkName_ = name;
        activeNetworkPath_ = path;
        activeNetworkPassword_ = session;
        cloudState_->vaultKey = key;
        networkRememberSaved_ = true;
        updateVaultList(id);
        if (explorer_) explorer_->setRemoteMode(true);
        searchEdit_->clear();
        searchTimer_->stop();
        refreshGallery();
        restoreGalleryFocus();
    };
    if (server.sessions.contains(key)) {
        enter(server.sessions.value(key));
        return;
    }
    auto resolved = location;
    QString account;
    if (!lookupNetworkPassword(location, &account) && !promptNetworkSignIn(resolved, &account)) return;
    if (generation != cloudState_->unlockGeneration || resolved.username != location.username) return;
    unlockServerVault(location, account, key, name, enter);
}

void MainWindow::openNetworkById(const QString& id, const QString& path, bool record) {
    const int separator = id.indexOf('/');
    if (separator > 0) {
        openCloudVault(id.left(separator), id.mid(separator + 1), path, record);
        return;
    }
    for (const auto& location : loadNetworkLocations()) {
        if (location.id == id) {
            openNetworkLocation(location, path, record);
            return;
        }
    }
    leaveNetworkMode();
    refreshGallery();
}

void MainWindow::openNetworkLocation(const NetworkLocation& chosen, const QString& path, bool record) {
    if (!vault_ || !vault_->is_unlocked()) return;
    if (pluginFolder_) leavePluginFolder();
    NetworkLocation location = chosen;
    QString password;
    QString error;
    if (!lookupNetworkPassword(location, &password, &error)) {
        if (!promptNetworkSignIn(location, &password)) return;
    }
    if (location.protocol == QStringLiteral("smb")) {
        QString connectError;
        if (!connectSmb(location, password, &connectError)) {
            showNotice(connectError);
            if (!promptNetworkSignIn(location, &password)) return;
            if (!connectSmb(location, password, &connectError)) {
                showNotice(connectError);
                return;
            }
        }
    }
    if (networkMode_ && !cloudState_->vaultKey.isEmpty()) leaveNetworkMode();
    ++cloudState_->unlockGeneration;
    cloudState_->vaultKey.clear();
    cloudState_->accountPassword = password;
    if (record && explorer_) explorer_->visitRemote(location.id, path);
    if (!networkMode_) tagFilterButton_->setSelectedTags({});
    activeNetworkId_ = location.id;
    activeNetworkName_ = location.name;
    activeNetworkPath_ = path;
    activeNetworkPassword_ = password;
    networkRememberSaved_ = false;
    networkMode_ = true;
    if (auto* locations = networkPanel_->findChild<QListWidget*>(QStringLiteral("networkList"))) {
        for (int i = 0; i < locations->count(); ++i) {
            if (locations->item(i)->data(Qt::UserRole).toString() == activeNetworkId_) {
                locations->setCurrentRow(i);
                break;
            }
        }
    }
    if (explorer_) explorer_->setRemoteMode(true);
    if (record) searchEdit_->clear();
    searchTimer_->stop();
    refreshGallery();
    restoreGalleryFocus();
}

void MainWindow::openNetworkFolder(const QString& path) {
    if (!networkMode_) return;
    if (explorer_) explorer_->visitRemote(vaultNavigationId(), path);
    activeNetworkPath_ = path;
    searchEdit_->clear();
    searchTimer_->stop();
    refreshGallery();
}

void MainWindow::activateRemoteEntry(const QString& path, bool folder) {
    if (!networkMode_ || path.isEmpty()) return;
    if (folder) {
        openNetworkFolder(path);
        return;
    }
    for (const auto& entry : networkBrowser_->entries()) {
        if (entry.path == path) {
            if (QSettings().value("network/internalViewer", true).toBool()) prepareCloudFile(entry, true);
            else beginCloudSystemOpen(entry);
            return;
        }
    }
}

std::shared_ptr<CloudDocument> MainWindow::cloudDestination(const QString& name) {
    auto cloud = std::make_shared<CloudDocument>();
    cloud->location = networkBrowser_->location();
    cloud->password = activeNetworkPassword_;
    cloud->entry.name = name;
    cloud->entry.path = activeNetworkPath_.isEmpty() ? name : activeNetworkPath_ + "/" + name;
    return cloud;
}

void MainWindow::scheduleCloudPreview() {
    if (!networkMode_ || !galleryPreview_ || !galleryPreview_->isVisible()
        || !QSettings().value("network/internalViewer", true).toBool()
        || !QSettings().value("network/automaticPreviews", true).toBool()) return;
    const auto revision = ++galleryCache_->selectionRevision;
    QTimer::singleShot(200, this, [this, revision] {
        if (revision != galleryCache_->selectionRevision || !networkMode_ || !galleryPreview_->isVisible()
            || contentStack_->currentWidget() != pages_) return;
        bool all = false;
        const auto entries = networkSelection(&all);
        if (all || entries.size() != 1 || entries.first().directory) return;
        ensureCloudThumbnail(entries.first(), true);
    });
}

PlayerWindow* MainWindow::ensureCloudPlayerWindow() {
    auto attachFallback = [this](PlayerWindow* window) {
        if (window->property("cloudFallbackConnected").toBool()) return;
        window->setProperty("cloudFallbackConnected", true);
        connect(window, &PlayerWindow::sourceOpenFailed, this,
            [this, window](const QString& error) {
                if (!window->property("cloudPlayback").toBool()) return;
                const QString path = window->property("cloudEntryPath").toString();
                if (path.isEmpty()) return;
                window->setProperty("cloudEntryPath", QString());
                showStatus(tr("Streaming failed (%1). Downloading a temporary encrypted copy…")
                    .arg(error), false);
                for (const auto& entry : networkBrowser_->entries()) {
                    if (entry.directory || entry.path != path) continue;
                    prepareCloudFile(entry, true, {}, true);
                    break;
                }
            });
    };
    if (playerWindow_ != nullptr) {
        attachFallback(playerWindow_);
        return playerWindow_;
    }
    auto* window = new PlayerWindow(vault_, 0, QString(), contentStack_, false, true);
    window->setAttribute(Qt::WA_DeleteOnClose);
    connect(window, &PlayerWindow::windowClosed, this, [this, window] {
        if (contentStack_ != nullptr && contentStack_->currentWidget() == window && pages_ != nullptr) {
            fadeStack(contentStack_, pages_);
        }
    });
    connect(window, &QDialog::destroyed, this, [this, window] {
        if (playerWindow_ == window) playerWindow_ = nullptr;
        if (contentStack_ != nullptr
            && ((pdfWindow_ != nullptr && contentStack_->currentWidget() == pdfWindow_)
                || (textPage_ != nullptr && contentStack_->currentWidget() == textPage_)
                || (peerBrowser_ != nullptr && contentStack_->currentWidget() == peerBrowser_))) {
            return;
        }
        QTimer::singleShot(0, this, [this] { restoreGalleryFocus(); });
    });
    connect(window, &PlayerWindow::detachRequested, this, [this] { popPlayer(); });
    connect(window, &PlayerWindow::dockRequested, this, [this] { embedPlayer(); });
    connect(window, &PlayerWindow::previousRequested, this, [this] { stepPlayback(-1); });
    connect(window, &PlayerWindow::nextRequested, this, [this] { stepPlayback(1); });
    connect(window, &PlayerWindow::playbackFinished, this, [this] { stepPlayback(1); });
    attachFallback(window);
    playerWindow_ = window;
    return window;
}

void MainWindow::beginCloudFallback(const RemoteEntry& entry, QByteArray initial) {
    prepareCloudFile(entry, true, std::move(initial), true);
}

void MainWindow::beginCloudPlayback(const RemoteEntry& entry) {
    if (!networkMode_ || entry.directory) return;
    const auto location = networkBrowser_->location();
    const QString password = activeNetworkPassword_;
    const CloudStream stream = openCloudStream(location, password, entry, 16LL * 1024 * 1024);
    if (!stream.source) {
        if (stream.authRequired) emit networkBrowser_->signInRequested();
        beginCloudFallback(entry);
        return;
    }
    if (!closeText()) return;
    closePdf();
    if (musicWindow_ != nullptr) musicWindow_->pauseForVideo();
    QVector<RemoteEntry> clips;
    int found = 0;
    for (const auto& candidate : networkBrowser_->entries()) {
        if (candidate.directory) continue;
        const FileIdentity identity = identityFromName(candidate.name);
        if (identity.route != 1 && identity.route != 3) continue;
        if (candidate.path == entry.path) found = clips.size();
        clips.append(candidate);
    }
    if (clips.isEmpty()) clips.append(entry);
    const int index = found + 1;
    const int count = clips.size();
    auto applyClip = [this, &entry, index, count](PlayerWindow* window) {
        window->setProperty("vaultOwner", vaultNavigationId());
        window->setProperty("cloudPlayback", true);
        window->setProperty("cloudEntryPath", entry.path);
        window->presentClip(entry.name, index, count, index > 1, index < count);
    };
    auto* window = ensureCloudPlayerWindow();
    window->playSource(stream.source, entry.name, entry.name);
    applyClip(window);
    if (window->isDetached()) window->presentViewer(this);
    else embedPlayer();
}

void MainWindow::beginCloudImage(const RemoteEntry& entry) {
    if (!networkMode_ || entry.directory) return;
    const qint64 cap = 128LL * 1024 * 1024;
    if (entry.size > cap) {
        beginCloudFallback(entry);
        return;
    }
    const auto location = networkBrowser_->location();
    const QString password = activeNetworkPassword_;
    const auto generation = galleryGeneration_;
    showStatus(tr("Loading %1…").arg(entry.name), false);
    auto* watcher = new QFutureWatcher<QImage>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, entry, generation] {
        const QImage image = watcher->result();
        watcher->deleteLater();
        if (!networkMode_ || generation != galleryGeneration_) return;
        showStatus({}, false);
        if (image.isNull()) {
            beginCloudFallback(entry);
            return;
        }
        if (!closeText()) return;
        closePdf();
        if (musicWindow_ != nullptr) musicWindow_->pauseForVideo();
        QVector<RemoteEntry> clips;
        int found = 0;
        for (const auto& candidate : networkBrowser_->entries()) {
            if (candidate.directory) continue;
            const FileIdentity identity = identityFromName(candidate.name);
            if (identity.route != 1 && identity.route != 3) continue;
            if (candidate.path == entry.path) found = clips.size();
            clips.append(candidate);
        }
        if (clips.isEmpty()) clips.append(entry);
        const int index = found + 1;
        const int count = clips.size();
        auto* window = ensureCloudPlayerWindow();
        window->playStillImage(image, entry.name);
        window->setProperty("vaultOwner", vaultNavigationId());
        window->setProperty("cloudPlayback", true);
        window->setProperty("cloudEntryPath", entry.path);
        window->presentClip(entry.name, index, count, index > 1, index < count);
        if (window->isDetached()) window->presentViewer(this);
        else embedPlayer();
    });
    watcher->setFuture(QtConcurrent::run([location, password, entry] {
        QString error;
        bool auth = false;
        bool ranged = false;
        const qint64 length = entry.size > 0 ? entry.size : 128LL * 1024 * 1024;
        const QByteArray bytes = fetchRemoteRange(location, password, entry.path, 0, length,
            &error, &auth, &ranged);
        QImage image;
        if (!bytes.isEmpty()) image.loadFromData(bytes);
        return image;
    }));
}

void MainWindow::stepCloudPlayback(const int delta) {
    if (!networkMode_ || delta == 0) return;
    QString currentPath;
    if (playerWindow_ != nullptr && playerWindow_->property("cloudPlayback").toBool())
        currentPath = playerWindow_->property("cloudEntryPath").toString();
    else if (pdfWindow_ != nullptr && pdfWindow_->property("cloudPlayback").toBool())
        currentPath = pdfWindow_->property("cloudEntryPath").toString();
    if (currentPath.isEmpty()) return;
    QVector<RemoteEntry> clips;
    int found = -1;
    for (const auto& candidate : networkBrowser_->entries()) {
        if (candidate.directory) continue;
        const FileIdentity identity = identityFromName(candidate.name);
        if (identity.route != 1 && identity.route != 3) continue;
        if (candidate.path == currentPath) found = clips.size();
        clips.append(candidate);
    }
    if (clips.isEmpty() || found < 0) return;
    const bool shuffle = playerWindow_ != nullptr && playerWindow_->shuffleOn();
    const bool repeatAll = playerWindow_ != nullptr && playerWindow_->repeatMode() == 1;
    int target = found;
    if (shuffle && clips.size() > 1) {
        int pick = QRandomGenerator::global()->bounded(clips.size() - 1);
        if (pick >= found) ++pick;
        target = pick;
    } else {
        target = found + (delta > 0 ? 1 : -1);
        if (target < 0 || target >= clips.size()) {
            if (!repeatAll) return;
            target = delta > 0 ? 0 : clips.size() - 1;
        }
    }
    if (target == found && playerWindow_ != nullptr) {
        playerWindow_->restartFromStart();
        return;
    }
    prepareCloudFile(clips.at(target), true);
}

void MainWindow::prepareCloudFile(const RemoteEntry& entry, bool open, QByteArray initial, bool forceDownload) {
    if (!networkMode_ || !vault_ || !vault_->is_unlocked() || entry.directory) return;
    auto doc = cloudDestination(entry.name);
    doc->entry = entry;
    if (!initial.isNull()) {
        // New record/note bytes: keep the encrypted temporary vault path that
        // the record editor and versioned save use.
        forceDownload = true;
    }
    if (!forceDownload && initial.isNull()) {
        if (!open) {
            ensureCloudThumbnail(entry, true);
            return;
        }
        if (!QSettings().value("network/internalViewer", true).toBool()) {
            beginCloudSystemOpen(entry);
            return;
        }
        const FileIdentity named = identityFromName(entry.name);
        if (named.route == 2) { beginCloudMusic(entry); return; }
        if (named.route == 3) { prepareCloudFile(entry, true, {}, true); return; }
        if (named.route == 1) {
            if (isImageFileName(entry.name) || isStillImageIdentity(named)) beginCloudImage(entry);
            else beginCloudPlayback(entry);
            return;
        }
        if (named.route == 0 && named.label != QStringLiteral("File")) {
            showNotice(tr("No internal viewer for this format. Right-click and choose Open with system app."));
            return;
        }
        // Text and unknown extensions: sniff the first bytes through an
        // authenticated range so cloud records still open in the record editor.
        const auto location = networkBrowser_->location();
        const QString password = activeNetworkPassword_;
        const auto generation = galleryGeneration_;
        showStatus(tr("Checking %1…").arg(entry.name), false);
        auto* prober = new QFutureWatcher<RemoteProbe>(this);
        connect(prober, &QFutureWatcherBase::finished, this,
            [this, prober, entry, generation] {
                const RemoteProbe probe = prober->result();
                prober->deleteLater();
                if (!networkMode_ || generation != galleryGeneration_) return;
                showStatus({}, false);
                if (!probe.ok) {
                    if (probe.authRequired) emit networkBrowser_->signInRequested();
                    showStatus(probe.error, true);
                    return;
                }
                FileIdentity identity = identityFromName(entry.name);
                if (!probe.head.isEmpty()) {
                    const FileIdentity sniff = identityFromBytes(
                        reinterpret_cast<const unsigned char*>(probe.head.constData()),
                        static_cast<std::size_t>(probe.head.size()));
                    if (sniff.label != QStringLiteral("File")) identity = sniff;
                }
                auto resolved = cloudDestination(entry.name);
                resolved->entry = entry;
                if (identity.route == 4 && isTextFileName(entry.name)) {
                    beginText(0, entry.name, resolved);
                    return;
                }
                if (identity.route == 5) { prepareCloudFile(entry, true, {}, true); return; }
                if (identity.route == 4) { beginText(0, entry.name, resolved); return; }
                if (identity.route == 2) { beginCloudMusic(entry); return; }
                if (identity.route == 3) { prepareCloudFile(entry, true, {}, true); return; }
                if (identity.route == 1) {
                    if (isStillImageIdentity(identity)) beginCloudImage(entry);
                    else beginCloudPlayback(entry);
                    return;
                }
                showNotice(tr("No internal viewer for this format. Right-click and choose Open with system app."));
            });
        prober->setFuture(QtConcurrent::run([location, password, entry] {
            return probeRemoteEntry(location, password, entry, 0, nullptr, false);
        }));
        return;
    }
    auto& cache = *galleryCache_;
    if (cache.pendingPreview == entry.path && initial.isNull()) {
        cache.openAfterPreview |= open;
        return;
    }
    if (cache.previewDocument && cache.previewDocument->entry.path == entry.path && initial.isNull()
        && cache.previewDocument->vault && cache.previewDocument->id > 0) {
        const auto existing = cache.previewDocument;
        if (open) beginPlayback(existing->id, entry.name, existing);
        return;
    }
    if (cache.previewStop) cache.previewStop->store(true);
    cache.previewDocument.reset();
    cache.previewStop = std::make_shared<std::atomic_bool>(false);
    cache.pendingPreview = entry.path;
    cache.openAfterPreview = open;
    const auto stop = cache.previewStop;
    const auto generation = galleryGeneration_;
    auto* watcher = new QFutureWatcher<CloudPreview>(this);
    showStatus(!initial.isNull() ? tr("Creating record…") :
        tr("Preparing %1 · %2").arg(entry.name, QLocale().formattedDataSize(entry.size)), false);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, stop, generation, initial] {
        const auto result = watcher->result();
        watcher->deleteLater();
        if (stop->load() || !networkMode_ || generation != galleryGeneration_ || !vault_ || !vault_->is_unlocked()) return;
        auto& cache = *galleryCache_;
        cache.pendingPreview.clear();
        const bool open = cache.openAfterPreview;
        cache.openAfterPreview = false;
        if (!result.error.isEmpty()) { showStatus(result.error, true); return; }
        showStatus({}, false);
        const auto loaded = result.document;
        cache.previewDocument = loaded;
        const auto& media = result.media;
        QPixmap thumbnail = QPixmap::fromImage(result.thumbnail);
        if (result.identity.route == 4) thumbnail = textDocumentPixmap(result.identity.label, 320);
        if (result.identity.route == 5) thumbnail = recordBadge(result.identity.label, loaded->entry.name, compactSize(loaded->entry.size), 320);
        for (int i = 0; i < iconList_->count(); ++i) {
            auto* tile = iconList_->item(i);
            if (tile->data(kRemotePathRole).toString() != loaded->entry.path) continue;
            tile->setData(Qt::UserRole + 26, result.identity.label);
            tile->setData(Qt::UserRole + 13, QString::fromStdString(media.artist));
            tile->setData(Qt::UserRole + 14, QString::fromStdString(media.title));
            tile->setData(Qt::UserRole + 27, QString::fromStdString(media.album));
            if (!thumbnail.isNull()) {
                tile->setData(Qt::UserRole + 4, thumbnail);
                tile->setIcon(QIcon(thumbnail));
            }
            break;
        }
        for (int i = 0; i < detailsTree_->topLevelItemCount(); ++i) {
            auto* row = detailsTree_->topLevelItem(i);
            if (row->data(0, kRemotePathRole).toString() != loaded->entry.path) continue;
            if (!thumbnail.isNull()) row->setIcon(0, QIcon(thumbnail));
            if (media.duration_ms) row->setText(2, QStringLiteral("%1:%2")
                .arg(media.duration_ms / 60000).arg(media.duration_ms / 1000 % 60, 2, 10, QLatin1Char('0')));
            if (media.width && media.height) row->setText(3, tr("%1 × %2").arg(media.width).arg(media.height));
            row->setText(4, media.codec_name.empty() ? result.identity.label : QString::fromStdString(media.codec_name));
            break;
        }
        if (!initial.isNull()) refreshGallery();
        if (open) beginPlayback(loaded->id, loaded->entry.name, loaded);
    });
    watcher->setFuture(QtConcurrent::run([doc, initial, stop] {
        CloudPreview result;
        result.document = doc;
        result.error = doc->load(*stop, initial.isNull() ? nullptr : &initial);
        if (!result.error.isEmpty() || stop->load()) return result;
        result.identity = identityForVideo(doc->vault, doc->id, doc->entry.name);
        if (result.identity.route == 1 || result.identity.route == 2) {
            auto info = doc->vault->media_info(doc->id);
            if (info) result.media = info.value();
            auto thumb = doc->vault->display_thumbnail(doc->id, 480);
            if (thumb && !thumb.value().bytes.empty())
                result.thumbnail.loadFromData(thumb.value().bytes.data(), int(thumb.value().bytes.size()));
        }
        return result;
    }));
}

void MainWindow::beginCloudMusic(const RemoteEntry& entry) {
    if (!networkMode_ || !vault_ || !vault_->is_unlocked() || entry.directory) return;
    if (!closeText()) return;
    closePdf();
    if (playerWindow_ != nullptr) {
        auto* dying = playerWindow_;
        playerWindow_ = nullptr;
        dying->close();
    }
    QVector<RemoteEntry> queue;
    int start = 0;
    for (const auto& candidate : networkBrowser_->entries()) {
        if (candidate.directory || !isAudioFileName(candidate.name)) continue;
        if (candidate.path == entry.path) start = queue.size();
        queue.append(candidate);
    }
    if (queue.isEmpty()) queue.append(entry);
    auto* const window = ensureMusicPlayer();
    const bool arriving = !window->isVisible();
    window->setProperty("vaultOwner", vaultNavigationId());
    window->playCloudQueue(vault_, networkBrowser_->location(), activeNetworkPassword_, queue, start);
    window->show();
    if (arriving) slideInBar(window);
}

void MainWindow::updateShareSpace(const QString& id, qint64 used, qint64 available) {
    if (id.isEmpty() || used < 0 || available < 0 || used > std::numeric_limits<qint64>::max() - available
            || used + available == 0) return;
    galleryCache_->space.insert(id, qMakePair(used, available));
    networkPanel_->setSpace(id, used, available);
    if (networkMode_ || currentFolderId_ != 0) return;
    const auto size = [](qint64 bytes) { return QLocale().formattedDataSize(bytes, 1, QLocale::DataSizeSIFormat); };
    const auto detail = tr("%1 free of %2").arg(size(available), size(used + available));
    for (int i = 0; i < iconList_->count(); ++i) {
        auto* tile = iconList_->item(i);
        if (tile->data(kNetworkIdRole).toString() != id) continue;
        tile->setData(kShareUsageRole, double(used) / (used + available));
        tile->setData(Qt::UserRole + 5, detail);
        tile->setToolTip(tile->data(Qt::UserRole + 1).toString() + "\n" + detail);
        break;
    }
    for (int i = 0; i < detailsTree_->topLevelItemCount(); ++i) {
        auto* row = detailsTree_->topLevelItem(i);
        if (row->data(0, kNetworkIdRole).toString() != id) continue;
        row->setText(1, tr("%1 free").arg(size(available)));
        row->setToolTip(1, detail);
        break;
    }
}

namespace {
struct CloudThumbTask {
    QString path;
    QString key;
    QImage image;
    RemoteProbe probe;
};
}

void MainWindow::applyCloudProbeResult(const RemoteEntry& entry, const QString& key,
    const RemoteProbe& probe, const QPixmap& pixmap) {
    if (!cloudState_ || entry.directory) return;
    auto known = cloudState_->rows.find(entry.path);
    if (known == cloudState_->rows.end() || known->key != key) return;
    FileIdentity identity = known->identity;
    if (!probe.head.isEmpty()) {
        const unsigned char* data = reinterpret_cast<const unsigned char*>(probe.head.constData());
        const FileIdentity sniff = identityFromBytes(data, static_cast<std::size_t>(probe.head.size()));
        if (isAudioFileName(entry.name)) identity = identityFromName(entry.name);
        else if (sniff.label != QStringLiteral("File")) identity = sniff;
        else identity = identityFromName(entry.name);
    } else if (identity.label.isEmpty()) {
        identity = identityFromName(entry.name);
    }
    known->identity = identity;
    known->identityReady = true;
    known->probe = probe;
    QPixmap thumb = pixmap;
    if (thumb.isNull()) {
        if (identity.route == 4) thumb = textDocumentPixmap(identity.label, 320);
        else if (identity.route == 5) thumb = recordBadge(identity.label, entry.name,
            compactSize(static_cast<std::uint64_t>(std::max<qint64>(0, entry.size))), 320);
        else if (identity.route == 3) thumb = pdfDocumentPixmap(320);
        else if (identity.route == 2) thumb = musicPlaceholder(96);
        else if (identity.route == 0) thumb = kindBadge(identity.label,
            compactSize(static_cast<std::uint64_t>(std::max<qint64>(0, entry.size))), 320);
    }
    if (!thumb.isNull() && (thumb.width() > 320 || thumb.height() > 320))
        thumb = thumb.scaled(320, 320, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    const QPixmap tiny = thumb.isNull() ? QPixmap()
        : thumb.scaled(32, 32, Qt::KeepAspectRatio, Qt::FastTransformation);
    QString durationText;
    if (probe.durationMs > 0) {
        durationText = QStringLiteral("%1:%2")
            .arg(probe.durationMs / 60000)
            .arg((probe.durationMs / 1000) % 60, 2, 10, QLatin1Char('0'));
    }
    for (int i = 0; i < iconList_->count(); ++i) {
        auto* tile = iconList_->item(i);
        if (tile->data(kRemotePathRole).toString() != entry.path) continue;
        tile->setData(Qt::UserRole + 26, identity.label);
        tile->setData(Qt::UserRole + 16, identity.route);
        tile->setData(Qt::UserRole + 15, identity.label);
        if (!probe.title.isEmpty()) tile->setData(Qt::UserRole + 14, probe.title);
        if (!probe.artist.isEmpty()) tile->setData(Qt::UserRole + 13, probe.artist);
        if (!probe.album.isEmpty()) tile->setData(Qt::UserRole + 27, probe.album);
        if (probe.durationMs > 0) {
            tile->setData(Qt::UserRole + 3, durationText);
            tile->setData(Qt::UserRole + 7, probe.durationMs);
        }
        if (probe.width > 0 && probe.height > 0) {
            tile->setData(Qt::UserRole + 8, static_cast<qlonglong>(probe.width) * probe.height);
        }
        if (!probe.codec.isEmpty()) tile->setData(Qt::UserRole + 11, probe.codec);
        if (!thumb.isNull()) {
            tile->setData(Qt::UserRole + 4, thumb);
            tile->setIcon(QIcon(tiny));
        }
        break;
    }
    if (!thumb.isNull()) {
        auto& state = *cloudState_;
        state.loadedOrder.removeAll(entry.path);
        state.loadedOrder.append(entry.path);
        while (state.loadedOrder.size() > 320) {
            const QString evict = state.loadedOrder.takeFirst();
            if (evict == entry.path) {
                state.loadedOrder.append(evict);
                break;
            }
            auto old = state.rows.find(evict);
            if (old == state.rows.end()) continue;
            old->requested = false;
            old->finished = false;
            const QPixmap placeholder(old->identity.route == 2
                ? QStringLiteral(":/arke/place-music.png")
                : QStringLiteral(":/arke/place-documents.png"));
            for (int i = 0; i < iconList_->count(); ++i) {
                auto* tile = iconList_->item(i);
                if (tile->data(kRemotePathRole).toString() != evict) continue;
                tile->setData(Qt::UserRole + 4, placeholder);
                tile->setIcon(QIcon(placeholder));
                break;
            }
            for (int i = 0; i < detailsTree_->topLevelItemCount(); ++i) {
                auto* row = detailsTree_->topLevelItem(i);
                if (row->data(0, kRemotePathRole).toString() != evict) continue;
                row->setIcon(0, QIcon(placeholder));
                break;
            }
        }
    }
    for (int i = 0; i < detailsTree_->topLevelItemCount(); ++i) {
        auto* row = detailsTree_->topLevelItem(i);
        if (row->data(0, kRemotePathRole).toString() != entry.path) continue;
        if (probe.durationMs > 0) row->setText(2, durationText);
        if (probe.width > 0 && probe.height > 0)
            row->setText(3, tr("%1 × %2").arg(probe.width).arg(probe.height));
        row->setText(4, !probe.codec.isEmpty() ? probe.codec : identity.label);
        if (!thumb.isNull()) row->setIcon(0, QIcon(tiny));
        break;
    }
}

void MainWindow::ensureCloudThumbnail(const RemoteEntry& entry, const bool priority) {
    if (!networkMode_ || !cloudState_ || entry.directory) return;
    auto& cs = *cloudState_;
    const auto known = cs.rows.find(entry.path);
    if (known == cs.rows.end() || known->requested) return;
    if (cs.queued.contains(entry.path) || cs.inFlight.contains(entry.path)) return;
    cs.queued.insert(entry.path);
    if (priority) cs.queue.prepend(entry.path);
    else cs.queue.append(entry.path);
    pumpCloudThumbnails();
}

void MainWindow::decorateCloudVisible() {
    if (!networkMode_ || !cloudState_ || !networkBrowser_ || !iconList_ || !detailsTree_) return;
    auto& cs = *cloudState_;
    const bool details = galleryStack_ != nullptr && galleryStack_->currentWidget() == detailsTree_;
    QAbstractItemView* view = details ? static_cast<QAbstractItemView*>(detailsTree_)
                                      : static_cast<QAbstractItemView*>(iconList_);
    if (view == nullptr || view->viewport() == nullptr) return;
    const int count = details ? detailsTree_->topLevelItemCount() : iconList_->count();
    QStringList order;
    order.reserve(count);
    for (int i = 0; i < count; ++i) {
        const QString path = details
            ? detailsTree_->topLevelItem(i)->data(0, kRemotePathRole).toString()
            : iconList_->item(i)->data(kRemotePathRole).toString();
        if (!path.isEmpty()) order.append(path);
    }
    if (order.isEmpty()) return;
    int columns = 1;
    if (!details && iconList_->viewMode() == QListView::IconMode) {
        const int gridWidth = std::max(1, iconList_->gridSize().width());
        columns = std::max(1, view->viewport()->width() / gridWidth);
    }
    const QModelIndex top = view->indexAt(QPoint(4, 4));
    const QModelIndex bottom = view->indexAt(
        QPoint(4, std::max(0, view->viewport()->height() - 4)));
    int first = top.isValid() ? top.row() : 0;
    int last = bottom.isValid() ? bottom.row() : first;
    if (!top.isValid()) {
        const int rowHeight = details
            ? std::max(1, detailsTree_->sizeHintForRow(0))
            : std::max(1, iconList_->gridSize().height());
        const int rows = std::max(1, view->viewport()->height() / rowHeight);
        last = std::min(count - 1, rows * columns + columns);
    } else {
        if (last < first) last = first;
        if (!bottom.isValid()) {
            const int rowHeight = details
                ? std::max(1, detailsTree_->sizeHintForRow(0))
                : std::max(1, iconList_->gridSize().height());
            const int rows = std::max(1, view->viewport()->height() / rowHeight);
            last = std::min(count - 1, first + rows * columns);
        }
        first = std::max(0, first - columns);
        last = std::min(count - 1, last + columns * 2);
    }
    // Only the viewport (plus a short look-ahead) is queued; queued work for
    // rows that scrolled away is canceled so a fast scroll never builds a
    // folder-sized backlog. In-flight requests finish and are cached.
    cs.queue.clear();
    cs.queued.clear();
    for (int index = last; index >= first; --index) {
        if (index < 0 || index >= order.size()) continue;
        const QString path = order.at(index);
        auto known = cs.rows.find(path);
        if (known == cs.rows.end() || known->requested) continue;
        if (cs.inFlight.contains(path) || cs.queued.contains(path)) continue;
        cs.queue.prepend(path);
        cs.queued.insert(path);
    }
    for (int index = last + 1; index < std::min(count, last + 13); ++index) {
        if (index < 0 || index >= order.size()) continue;
        const QString path = order.at(index);
        auto known = cs.rows.find(path);
        if (known == cs.rows.end() || known->requested || known->finished) continue;
        if (cs.queued.contains(path) || cs.inFlight.contains(path)) continue;
        cs.queued.insert(path);
        cs.queue.append(path);
    }
    pumpCloudThumbnails();
}

void MainWindow::pumpCloudThumbnails() {
    if (!networkMode_ || !cloudState_ || !networkBrowser_) return;
    auto& cs = *cloudState_;
    const QString locationId = activeNetworkId_;
    while (cs.active < 4 && !cs.queue.isEmpty()) {
        const QString path = cs.queue.takeFirst();
        cs.queued.remove(path);
        auto known = cs.rows.find(path);
        if (known == cs.rows.end() || known->requested || known->finished) continue;
        if (cs.inFlight.contains(path)) continue;
        const RemoteEntry* found = nullptr;
        for (const auto& entry : networkBrowser_->entries()) {
            if (!entry.directory && entry.path == path) {
                found = &entry;
                break;
            }
        }
        if (found == nullptr) continue;
        const RemoteEntry entry = *found;
        const QString key = known->key;
        const auto cached = cs.memory.find(key);
        if (cached != cs.memory.end() && !cached.value().isNull()) {
            const RemoteProbe previous = known->probe;
            known->requested = true;
            known->finished = true;
            applyCloudProbeResult(entry, key, previous, cached.value());
            continue;
        }
        const auto location = networkBrowser_->location();
        const QString password = activeNetworkPassword_;
        const bool serverThumbnails = networkBrowser_->hasServerThumbnails();
        const auto generation = cs.generation;
        const auto cancel = cs.cancel;
        cs.inFlight.insert(path);
        ++cs.active;
        auto* watcher = new QFutureWatcher<CloudThumbTask>(this);
        connect(watcher, &QFutureWatcherBase::finished, this,
            [this, watcher, path, key, entry, generation] {
                const CloudThumbTask result = watcher->result();
                watcher->deleteLater();
                if (!cloudState_) return;
                auto& state = *cloudState_;
                state.active = std::max(0, state.active - 1);
                if (generation != state.generation) {
                    pumpCloudThumbnails();
                    return;
                }
                state.inFlight.remove(path);
                if (!networkMode_) {
                    pumpCloudThumbnails();
                    return;
                }
                auto row = state.rows.find(path);
                if (row == state.rows.end() || row->key != key) {
                    pumpCloudThumbnails();
                    return;
                }
                row->requested = true;
                row->finished = true;
                row->probe = result.probe;
                QPixmap pixmap;
                if (!result.image.isNull()) {
                    pixmap = QPixmap::fromImage(result.image);
                    if (pixmap.width() > 320 || pixmap.height() > 320)
                        pixmap = pixmap.scaled(320, 320, Qt::KeepAspectRatio, Qt::SmoothTransformation);
                    state.memory.insert(key, pixmap);
                    state.memoryOrder.push_back(key);
                    while (state.memoryOrder.size() > 256) {
                        const QString evict = state.memoryOrder.front();
                        state.memoryOrder.pop_front();
                        state.memory.remove(evict);
                    }
                }
                applyCloudProbeResult(entry, key, result.probe, pixmap);
                pumpCloudThumbnails();
            });
        watcher->setFuture(QtConcurrent::run(cs.pool,
            [location, password, entry, key, locationId, cancel, serverThumbnails] {
                CloudThumbTask result;
                result.path = entry.path;
                result.key = key;
                if (cancel && cancel->load()) return result;
                const QString suffix = QFileInfo(entry.name).suffix().toLower();
                const bool imageOrPdf = isImageFileName(entry.name) || suffix == QStringLiteral("pdf");
                if (imageOrPdf && !serverThumbnails) {
                    const QImage cached = loadCloudDiskThumbnailSafe(locationId, key);
                    if (!cached.isNull() && !(cancel && cancel->load())) {
                        result.image = cached;
                        result.probe.ok = true;
                        result.probe.image = cached;
                        return result;
                    }
                }
                QImage serverImage;
                if (serverThumbnails && !(cancel && cancel->load())) {
                    QString error;
                    const QImage fetched = fetchRemoteThumbnail(location, password,
                        entry.path, 320, &error);
                    if (!fetched.isNull()) serverImage = fetched;
                }
                if (cancel && cancel->load()) return result;
                if (!serverImage.isNull() && imageOrPdf) {
                    result.probe.ok = true;
                    result.probe.image = serverImage;
                    result.image = serverImage;
                    if (!(cancel && cancel->load()))
                        storeCloudDiskThumbnailSafe(locationId, key, serverImage);
                    return result;
                }
                RemoteProbe probe = probeRemoteEntry(location, password, entry, 320,
                    cancel.get(), serverImage.isNull());
                if (!serverImage.isNull() && probe.image.isNull()) {
                    probe.image = serverImage;
                    probe.ok = true;
                }
                result.probe = probe;
                if (!probe.image.isNull()) {
                    QImage image = probe.image;
                    if (image.width() > 320 || image.height() > 320)
                        image = image.scaled(320, 320, Qt::KeepAspectRatio, Qt::SmoothTransformation);
                    result.image = image;
                    if (!(cancel && cancel->load()))
                        storeCloudDiskThumbnailSafe(locationId, key, image);
                } else if (!serverImage.isNull()) {
                    result.image = serverImage;
                }
                return result;
            }));
    }
}

void MainWindow::renderNetworkGallery() {
    if (!networkMode_ || !vault_ || !vault_->is_unlocked()) return;
    galleryListing_ = networkBrowser_->loading();
    detailsTree_->clear();
    iconList_->clear();
    if (cloudState_) {
        if (cloudState_->cancel) cloudState_->cancel->store(true);
        cloudState_->cancel = std::make_shared<std::atomic_bool>(false);
        ++cloudState_->generation;
        cloudState_->rows.clear();
        cloudState_->queue.clear();
        cloudState_->queued.clear();
        cloudState_->inFlight.clear();
        cloudState_->loadedOrder.clear();
    }
    const QString error = networkBrowser_->error();
    emptyState_->setTextFormat(Qt::PlainText);
    static const QPixmap document(QStringLiteral(":/arke/place-documents.png"));
    static const QPixmap audio(QStringLiteral(":/arke/place-music.png"));
    int count = 0;
    qint64 bytes = 0;
    if (cloudState_->showingVaults) {
        const auto& server = cloudState_->servers[activeNetworkId_];
        const QPixmap cloud(QStringLiteral(":/arke/place-cloud.png"));
        for (auto it = server.names.cbegin(); it != server.names.cend(); ++it) {
            if (!it.value().contains(searchText_, Qt::CaseInsensitive)) continue;
            addLibraryEntry(iconList_, detailsTree_, 0, kKindNetwork, it.value(),
                server.sessions.contains(it.key()) ? tr("Unlocked vault") : tr("Locked vault"),
                cloud, activeNetworkId_ + "/" + it.key());
            ++count;
        }
    }
    for (const auto& entry : networkBrowser_->entries()) {
        if (!entry.name.contains(searchText_, Qt::CaseInsensitive)) continue;
        const auto size = entry.directory ? tr("Folder") : QLocale().formattedDataSize(entry.size);
        addLibraryEntry(iconList_, detailsTree_, 0, entry.directory ? kKindRemoteFolder : kKindRemoteFile,
            entry.name, size, entry.directory ? folderPixmap() : (isAudioFileName(entry.name) ? audio : document), {}, entry.path);
        auto* tile = iconList_->item(count);
        auto* row = detailsTree_->topLevelItem(count);
        tile->setData(Qt::UserRole + 6, entry.size);
        row->setData(1, Qt::UserRole, entry.size);
        if (!entry.directory) {
            const FileIdentity identity = identityFromName(entry.name);
            tile->setData(Qt::UserRole + 26, identity.label);
            tile->setData(Qt::UserRole + 16, identity.route);
            row->setText(4, identity.label);
            if (cloudState_) {
                CloudState::PathState state;
                state.key = cloudEntryKey(activeNetworkId_ + "/" + cloudState_->vaultKey, entry);
                state.identity = identity;
                state.identityReady = identity.route != 0 || identity.label != QStringLiteral("File");
                cloudState_->rows.insert(entry.path, state);
            }
        }
        if (entry.modified.isValid()) {
            row->setText(6, QLocale().toString(entry.modified.toLocalTime(), QLocale::ShortFormat));
            row->setData(6, Qt::UserRole, entry.modified.toSecsSinceEpoch());
            tile->setData(Qt::UserRole + 7, entry.modified.toSecsSinceEpoch());
        }
        if (!entry.directory) bytes += std::max<qint64>(0, entry.size);
        ++count;
    }
    if (count) sortGalleryItems();
    emptyState_->setVisible(!count);
    if (!count) {
        QString message = searchText_.isEmpty() ? tr("Drop files or folders here to upload, or use +") : tr("No matches");
        if (cloudState_->showingVaults && searchText_.isEmpty())
            message = cloudState_->servers.value(activeNetworkId_).owner
                ? tr("Choose New vault under the server in the sidebar.") : tr("No vaults available.");
        if (!error.isEmpty()) message = error;
        if (galleryListing_) message = tr("Loading…");
        emptyState_->setText(message);
    }
    const auto itemCount = count == 1 ? tr("1 item") : tr("%1 items").arg(count);
    QString summary = cloudState_->showingVaults ? itemCount : tr("%1 · %2").arg(itemCount, compactSize(bytes));
    const auto used = networkBrowser_->usedBytes();
    const auto freeBytes = networkBrowser_->availableBytes();
    if (used >= 0 && freeBytes >= 0 && used <= std::numeric_limits<qint64>::max() - freeBytes) {
        const auto size = [](qint64 n) {
            return QLocale().formattedDataSize(n, 2, QLocale::DataSizeSIFormat);
        };
        summary = tr("%1 · %2 of %3 used · %4 free")
            .arg(itemCount, size(used), size(used + freeBytes), size(freeBytes));
    }
    setFooterSummary(galleryListing_ ? tr("Loading…") : summary);
    iconList_->doItemsLayout();
    detailsTree_->doItemsLayout();
    layoutLibraryChrome();
    if (!cloudState_->showingVaults && !galleryListing_ && count > 0) decorateCloudVisible();
}

void MainWindow::leaveNetworkMode() {
    ++cloudState_->unlockGeneration;
    cloudState_->vaultKey.clear();
    cloudState_->accountPassword.clear();
    if (!networkMode_) return;
    if (galleryCache_->previewStop) galleryCache_->previewStop->store(true);
    galleryCache_->previewDocument.reset();
    if (cloudState_) {
        if (cloudState_->cancel) cloudState_->cancel->store(true);
        ++cloudState_->generation;
        cloudState_->rows.clear();
        cloudState_->queue.clear();
        cloudState_->queued.clear();
        cloudState_->inFlight.clear();
        cloudState_->loadedOrder.clear();
    }
    networkMode_ = false;
    cloudState_->showingVaults = false;
    searchEdit_->clear();
    searchTimer_->stop();
    if (auto* locations = networkPanel_->findChild<QListWidget*>(QStringLiteral("networkList")))
        locations->clearSelection();
    if (explorer_) explorer_->setRemoteMode(false);
    networkBrowser_->clear();
    activeNetworkId_.clear();
    activeNetworkName_.clear();
    activeNetworkPath_.clear();
    activeNetworkPassword_.clear();
    showStatus({}, false);
}

namespace {
// The path bar's crumbs share one stylesheet; the states are properties so that a drag
// highlight cannot rewrite it. min-height is explicit because a widget stylesheet that
// replaced this one used to drop the application's height rule, collapsing the row.
const QString kCrumbStyle = QStringLiteral(
    "QPushButton { color: #8ec8ff; background: transparent; border: none;"
    " padding: 2px 4px; min-height: 36px; }"
    "QPushButton[crumbCurrent=\"true\"] { color: white; }"
    "QPushButton[dropTarget=\"true\"] { color: white;"
    " background: rgba(38, 114, 200, 150); border-radius: 8px; }");
} // namespace

// Let Qt assign space to the button before eliding. Fixed-width labels
// were clipped in the middle of both words with a secondary pane open.
class PathSegment final : public QPushButton {
public:
    PathSegment(const QString& name, QWidget* parent) : QPushButton(parent), fullName_(name) {
        setText(QString(name).replace("&","&&"));
        setAccessibleName(name);
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    }

    QSize sizeHint() const override {
        auto hint = QPushButton::sizeHint();
        hint.setWidth(std::min(184, fontMetrics().horizontalAdvance(fullName_) + 18));
        return hint;
    }

    QSize minimumSizeHint() const override {
        auto hint = sizeHint();
        hint.setWidth(0);
        return hint;
    }

protected:
    void resizeEvent(QResizeEvent* event) override {
        QPushButton::resizeEvent(event);
        const auto display = fontMetrics().elidedText(fullName_, Qt::ElideMiddle, std::max(0,width()-15));
        const auto escaped = QString(display).replace("&","&&");
        if (text() != escaped) setText(escaped);
    }
private:
    QString fullName_;
};

void MainWindow::rebuildBreadcrumb() {
    if (crumbLayout_ == nullptr) {
        return;
    }
    const bool compact = explorer_ && explorer_->isEnabled();
    if (explorer_) explorer_->sync();
    while (QLayoutItem* item = crumbLayout_->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    auto addButton = [this, compact](const QString& text, const std::int64_t id, const bool current,
                                   const QString& remote = QString()) {
        QPushButton* button = compact ? static_cast<QPushButton*>(new PathSegment(text, crumbHost_))
                                      : new QPushButton(text, crumbHost_);
        button->setFlat(true);
        button->setCursor(Qt::PointingHandCursor);
        button->setAcceptDrops(!networkMode_);
        button->setProperty("mvpDropFolder", static_cast<qlonglong>(id));
        button->setProperty("crumbCurrent", current);
        button->setProperty("dropTarget", false);
        button->installEventFilter(this);
        // One stylesheet for every crumb, switched by properties rather than replaced by
        // setStyleSheet(). Replacing the stylesheet of a live button changes its size hint:
        // the header then shrinks and clips the path bar. The explicit min-height keeps the
        // row's height independent of whether an application-level rule survives a restyle.
        button->setStyleSheet(compact ? QStringLiteral(
            "QPushButton { background: transparent; padding: 2px 6px; min-height: 24px;"
            " color: palette(text); border: none; border-radius: 5px; }"
            "QPushButton[crumbCurrent=\"true\"] { font-weight: 600; }"
            "QPushButton:hover { background: rgba(140,140,150,30); }"
            "QPushButton[dropTarget=\"true\"] { background: palette(highlight); color: palette(highlighted-text); }")
            : kCrumbStyle);
        button->setToolTip(text);
        if (compact) {
            button->setMaximumWidth(button->sizeHint().width());
        }
        connect(button, &QPushButton::clicked, this, [this, id, remote] {
            if (remote.isNull()) openFolder(id);
            else openNetworkFolder(remote);
        });
        crumbLayout_->addWidget(button, compact && current ? 2 : 0);
    };
    if (networkMode_) {
        addButton(tr("Library"), 0, false);
        QStringList labels{activeNetworkName_};
        if (!activeNetworkPath_.isEmpty()) labels += activeNetworkPath_.split('/');
        QString path = QStringLiteral("");
        for (int i = 0; i < labels.size(); ++i) {
            if (i) path += (path.isEmpty() ? QString() : QStringLiteral("/")) + labels[i];
            if (compact && i > 0 && i < labels.size() - 2) continue;
            auto* separator = new QLabel(QStringLiteral("›"), crumbHost_);
            crumbLayout_->addWidget(separator);
            addButton(labels[i], 0, i == labels.size() - 1, path);
        }
        crumbLayout_->addStretch(1);
        layoutLibraryChrome();
        return;
    }
    std::vector<std::pair<std::int64_t, QString>> chain;
    std::int64_t id = currentFolderId_;
    for (int guard = 0; guard < 64 && id != 0; ++guard) {
        const core::FolderInfo* found = nullptr;
        for (const auto& folder : folders_) {
            if (folder.id == id) {
                found = &folder;
                break;
            }
        }
        if (found == nullptr) {
            break;
        }
        chain.push_back({id, QString::fromStdString(found->name)});
        id = found->parent_id;
    }
    addButton(QStringLiteral("Library"), 0, chain.empty());
    const int count = compact ? std::min<int>(chain.size(), 2) : static_cast<int>(chain.size());
    if (count < static_cast<int>(chain.size())) {
        auto* more = new QPushButton(QStringLiteral("…"), crumbHost_);
        more->setToolTip(QStringLiteral("Show parent folders"));
        more->setStyleSheet(QStringLiteral("QPushButton { border:none; min-height:24px; padding:0 4px; background:transparent; }"));
        connect(more, &QPushButton::clicked, this, [this, chain, count, more] {
            QMenu menu(this);
            for (int i = static_cast<int>(chain.size()) - 1; i >= count; --i) {
                menu.addAction(chain[i].second)->setData(qlonglong(chain[i].first));
            }
            if (auto* chosen = menu.exec(more->mapToGlobal(QPoint(0, more->height()))))
                openFolder(chosen->data().toLongLong());
        });
        crumbLayout_->addWidget(more);
    }
    for (int index = count - 1; index >= 0; --index) {
        auto* slash = new QLabel(compact ? QString() : QStringLiteral("/"), crumbHost_);
        if (compact) slash->setPixmap(icons::lucide(QStringLiteral("arke/chevron-right"), icons::Tone::Quiet).pixmap(14,14));
        slash->setStyleSheet(QStringLiteral("color: #8e8e93; background: transparent;"));
        crumbLayout_->addWidget(slash);
        addButton(chain[static_cast<std::size_t>(index)].second,
            chain[static_cast<std::size_t>(index)].first, index == 0);
    }
    crumbLayout_->addStretch(1);
    // The bar's geometry was computed from a hint taken before these crumbs existed.
    layoutLibraryChrome();
}

void MainWindow::beginNewFolder() {
    if (networkMode_) {
        networkTransfer(8);
        return;
    }
    if (!vault_ || !vault_->is_unlocked() || batchBusy_) {
        return;
    }
    InWindowSheet prompt(this);
    prompt.setTitle(QStringLiteral("New folder"));
    prompt.setMessage(QStringLiteral("Name"));
    prompt.addTextEntry(QLineEdit::Normal, QString(), QStringLiteral("Folder name"));
    prompt.addButton(QStringLiteral("Cancel"), 0, false, QStringLiteral("x"));
    prompt.addButton(QStringLiteral("Create"), 1, true, QStringLiteral("plus"));
    if (prompt.run() != 1) {
        return;
    }
    const QString name = prompt.text();
    auto created = vault_->create_folder(currentFolderId_, name.toStdString());
    if (!created) {
        setError(galleryStatus_, vaultErrorText(created.error()));
        galleryStatus_->setVisible(true);
        return;
    }
    setError(galleryStatus_, {});
    refreshGallery();
}

void MainWindow::beginRenameFolder(const std::int64_t folder_id) {
    if (!vault_ || !vault_->is_unlocked()) {
        return;
    }
    QString current;
    for (const auto& folder : folders_) {
        if (folder.id == folder_id) {
            current = QString::fromStdString(folder.name);
            break;
        }
    }
    InWindowSheet prompt(this);
    prompt.setTitle(QStringLiteral("Rename folder"));
    prompt.setMessage(QStringLiteral("Name"));
    prompt.addTextEntry(QLineEdit::Normal, current, QStringLiteral("Folder name"));
    prompt.addButton(QStringLiteral("Cancel"), 0, false, QStringLiteral("x"));
    prompt.addButton(QStringLiteral("Rename"), 1, true, QStringLiteral("pencil"));
    if (prompt.run() != 1) {
        return;
    }
    const QString name = prompt.text();
    auto renamed = vault_->rename_folder(folder_id, name.toStdString());
    if (!renamed) {
        setError(galleryStatus_, vaultErrorText(renamed.error()));
        galleryStatus_->setVisible(true);
        return;
    }
    setError(galleryStatus_, {});
    refreshGallery();
}

void MainWindow::beginRemoveFolder(const std::int64_t folder_id) {
    if (!vault_ || !vault_->is_unlocked()) {
        return;
    }
    QString name = QStringLiteral("this folder");
    std::int64_t parent = 0;
    for (const auto& folder : folders_) {
        if (folder.id == folder_id) {
            name = QString::fromStdString(folder.name);
            parent = folder.parent_id;
            break;
        }
    }
    int inside = 0;
    auto listed = vault_->list_videos();
    if (listed) {
        std::vector<std::int64_t> tree;
        tree.push_back(folder_id);
        for (std::size_t index = 0; index < tree.size(); ++index) {
            for (const auto& folder : folders_) {
                if (folder.parent_id == tree[index]) {
                    tree.push_back(folder.id);
                }
            }
        }
        for (const auto& video : listed.value()) {
            if (std::find(tree.begin(), tree.end(), video.folder_id) != tree.end()) {
                ++inside;
            }
        }
    }
    InWindowSheet box(this);
    box.setTitle(QStringLiteral("Remove folder"));
    box.setMessage(QStringLiteral("Remove \"%1\"?\n\n%2").arg(name, inside > 0
        ? QStringLiteral("Delete %1 file(s) inside this folder? This cannot be undone.").arg(inside)
        : QStringLiteral("This folder is empty\nDrop files here or use + to add something.")));
    box.addButton(QStringLiteral("Cancel"), 0, false, QStringLiteral("x"));
    box.addButton(inside > 0 ? QStringLiteral("Delete") : QStringLiteral("Remove folder"), 1, true);
    if (box.run() != 1) {
        return;
    }
    auto removed = vault_->remove_folder(folder_id);
    if (!removed) {
        setError(galleryStatus_, vaultErrorText(removed.error()));
        galleryStatus_->setVisible(true);
        return;
    }
    std::int64_t cursor = currentFolderId_;
    bool leaving = false;
    for (int guard = 0; guard < 64 && cursor != 0; ++guard) {
        if (cursor == folder_id) {
            leaving = true;
            break;
        }
        std::int64_t next = 0;
        for (const auto& folder : folders_) {
            if (folder.id == cursor) {
                next = folder.parent_id;
                break;
            }
        }
        cursor = next;
    }
    if (leaving) {
        currentFolderId_ = parent;
    }
    setError(galleryStatus_, {});
    refreshGallery();
}

void MainWindow::beginRenameVideo(const std::int64_t video_id) {
    if (!vault_ || !vault_->is_unlocked()) {
        return;
    }
    QString current;
    if (galleryStack_->currentWidget() == detailsTree_) {
        for (int index = 0; index < detailsTree_->topLevelItemCount(); ++index) {
            auto* item = detailsTree_->topLevelItem(index);
            if (item->data(0, Qt::UserRole).toLongLong() == video_id
                && item->data(0, Qt::UserRole + 12).toInt() == 0) {
                current = item->text(0);
                break;
            }
        }
    } else if (auto* item = galleryIconItem(video_id)) {
        current = item->data(Qt::UserRole + 1).toString();
    }
    InWindowSheet prompt(this);
    prompt.setTitle(QStringLiteral("Rename"));
    prompt.setMessage(QStringLiteral("Name"));
    prompt.addTextEntry(QLineEdit::Normal, current, QStringLiteral("Name"));
    prompt.addButton(QStringLiteral("Cancel"), 0, false, QStringLiteral("x"));
    prompt.addButton(QStringLiteral("Rename"), 1, true, QStringLiteral("pencil"));
    if (prompt.run() != 1) {
        return;
    }
    const QString name = prompt.text();
    auto renamed = vault_->rename_video(video_id, name.toStdString());
    if (!renamed) {
        setError(galleryStatus_, vaultErrorText(renamed.error()));
        galleryStatus_->setVisible(true);
        return;
    }
    setError(galleryStatus_, {});
    refreshGallery();
}

void MainWindow::beginNewRecord() {
    if (!vault_ || !vault_->is_unlocked()) {
        return;
    }
    const auto targetVault = vault_;
    const auto targetShare = activeNetworkId_;
    const auto targetPath = activeNetworkPath_;
    const bool remote = networkMode_;
    InWindowSheet prompt(this);
    prompt.setTitle(QStringLiteral("New record"));
    prompt.setMessage(QStringLiteral("A record file holds a list of typed records."));
    QLineEdit* titleEntry = prompt.addTextEntry(QLineEdit::Normal, {}, QStringLiteral("Title"));
    prompt.addButton(QStringLiteral("Cancel"), 0, false);
    prompt.addButton(QStringLiteral("Create"), 1, true, QStringLiteral("plus"));
    if (prompt.run() != 1 || vault_ != targetVault || !vault_->is_unlocked()
        || remote != networkMode_ || targetShare != activeNetworkId_ || targetPath != activeNetworkPath_) {
        return;
    }
    const QString title = titleEntry->text().trimmed();
    if (title.isEmpty()) {
        showStatus(QStringLiteral("A record needs a title."), true);
        return;
    }

    // The item is created before the editor opens, so it appears in this folder
    // immediately — the same shape as creating a folder. The content is an empty
    // file of records, which keeps the item recognisable as a record before its
    // first record is added; a zero-byte item could not be routed to the editor.
    // The title lives on the library item, not inside the content.
    RecordDocument document;
    createRecordItem(title, serializeRecord(document));
}

// Shared by New record and New from template: import the content as an item in the open
// folder, refresh, then open the editor on it.
void MainWindow::createRecordItem(const QString& title, const QByteArray& bytes) {
    if (networkMode_) {
        if (title.contains('/') || title.contains('\\') || title.contains(':') || title == "." || title == "..") {
            showStatus(tr("Choose a record name without path separators."), true);
            return;
        }
        auto entry = cloudDestination(title)->entry;
        entry.size = bytes.size();
        prepareCloudFile(entry, true, bytes);
        return;
    }
    const auto vault = vault_;
    const auto folder_id = currentFolderId_;
    auto* watcher = new QFutureWatcher<std::shared_ptr<core::Result<std::int64_t>>>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, title] {
        const auto outcome = *watcher->result();
        watcher->deleteLater();
        if (!outcome) {
            setError(galleryStatus_, vaultErrorText(outcome.error()));
            galleryStatus_->setVisible(true);
            return;
        }
        setError(galleryStatus_, {});
        refreshGallery();
        beginRecord(outcome.value(), title);
    });
    watcher->setFuture(QtConcurrent::run([vault, bytes, title, folder_id] {
        const std::span<const unsigned char> content(
            reinterpret_cast<const unsigned char*>(bytes.constData()),
            static_cast<std::size_t>(bytes.size()));
        return std::make_shared<core::Result<std::int64_t>>(
            vault->import_bytes(content, title.toStdString(), folder_id));
    }));
}

void MainWindow::beginRecord(const std::int64_t video_id, const QString& title, std::shared_ptr<CloudDocument> cloud) {
    if (!vault_ || !vault_->is_unlocked() || video_id <= 0) {
        return;
    }
    closePdf();
    if (playerWindow_ != nullptr) {
        auto* dying = playerWindow_;
        playerWindow_ = nullptr;
        dying->close();
    }
    if (recordWindow_ == nullptr) {
        auto* window = new RecordWindow(contentStack_);
        window->setAttribute(Qt::WA_DeleteOnClose);
        connect(window, &QObject::destroyed, this, [this, window] {
            if (recordWindow_ == window) {
                recordWindow_ = nullptr;
                if (contentStack_ != nullptr && pages_ != nullptr
                    && playerWindow_ == nullptr) {
                    fadeStack(contentStack_, pages_);
                }
            }
            QTimer::singleShot(0, this, [this] { restoreGalleryFocus(); });
        });
        connect(window, &RecordWindow::closeRequested, this, [this] { closeRecord(); });
        connect(window, &RecordWindow::saved, this, [this] { refreshGallery(); });
        // A saved template is a new library item; refresh so it is there when the user goes back.
        connect(window, &RecordWindow::templateSaved, this, [this](const QString&) { refreshGallery(); });
        recordWindow_ = window;
    }
    if (cloud) {
        recordWindow_->setProperty("vaultOwner", vaultNavigationId());
        recordWindow_->setRemoteSave([cloud](const QByteArray& content) { return cloud->save(content); });
    } else {
        recordWindow_->setProperty("vaultOwner", QString());
        recordWindow_->setRemoteSave({});
    }
    recordWindow_->openRecord(cloud ? cloud->vault : vault_, video_id, title, cloud ? 0 : currentFolderId_);
    if (contentStack_ != nullptr && contentStack_->indexOf(recordWindow_) < 0) {
        contentStack_->addWidget(recordWindow_);
    }
    if (contentStack_ != nullptr) {
        fadeStack(contentStack_, recordWindow_);
    }
    recordWindow_->show();
    recordWindow_->setFocus();
}

void MainWindow::closeRecord() {
    if (recordWindow_ == nullptr) {
        return;
    }
    auto* dying = recordWindow_;
    recordWindow_ = nullptr;
    if (contentStack_ != nullptr) {
        const bool showing = contentStack_->currentWidget() == dying;
        contentStack_->removeWidget(dying);
        if (showing && pages_ != nullptr) {
            fadeStack(contentStack_, pages_);
        }
    }
    dying->close();
}

void MainWindow::beginMoveSelection(const std::int64_t moving_folder_id) {
    if (!vault_ || !vault_->is_unlocked()) {
        return;
    }
    std::vector<std::int64_t> blocked;
    if (moving_folder_id > 0) {
        blocked.push_back(moving_folder_id);
        for (std::size_t index = 0; index < blocked.size(); ++index) {
            for (const auto& folder : folders_) {
                if (folder.parent_id == blocked[index]) {
                    blocked.push_back(folder.id);
                }
            }
        }
    }
    std::int64_t destination = 0;
    if (!chooseFolder(QStringLiteral("Move to"), blocked, &destination)) {
        return;
    }
    if (moving_folder_id > 0) {
        auto moved = vault_->move_folder(moving_folder_id, destination);
        if (!moved) {
            setError(galleryStatus_, vaultErrorText(moved.error()));
            galleryStatus_->setVisible(true);
            return;
        }
    } else {
        const auto ids = selectedVideoIds();
        for (const auto id : ids) {
            auto moved = vault_->move_video(id, destination);
            if (!moved) {
                setError(galleryStatus_, vaultErrorText(moved.error()));
                galleryStatus_->setVisible(true);
                refreshGallery();
                return;
            }
        }
    }
    setError(galleryStatus_, {});
    refreshGallery();
}

bool MainWindow::chooseFolder(const QString& title, const std::vector<std::int64_t>& blocked,
    std::int64_t* chosen, const QString& action) {
    auto blockedHas = [&blocked](const std::int64_t id) {
        for (const auto id_value : blocked) {
            if (id_value == id) {
                return true;
            }
        }
        return false;
    };
    auto pathFor = [this](const std::int64_t folder_id) {
        QStringList parts;
        std::int64_t cursor = folder_id;
        for (int guard = 0; guard < 64 && cursor != 0; ++guard) {
            const core::FolderInfo* found = nullptr;
            for (const auto& folder : folders_) {
                if (folder.id == cursor) {
                    found = &folder;
                    break;
                }
            }
            if (found == nullptr) {
                break;
            }
            parts.prepend(QString::fromStdString(found->name));
            cursor = found->parent_id;
        }
        return parts.isEmpty() ? QStringLiteral("Library") : parts.join(QStringLiteral(" / "));
    };

    InWindowSheet dialog(this);
    dialog.setTitle(title);
    auto* layout = dialog.body();
    if (!action.isEmpty()) {
        auto* hint = new QLabel(tr("Choose a destination in your local vault."));
        hint->setWordWrap(true);
        layout->addWidget(hint);
    }
    auto* list = new QListWidget();
    if (!blockedHas(0)) {
        auto* root = new QListWidgetItem(QStringLiteral("Library"), list);
        root->setData(Qt::UserRole, static_cast<qlonglong>(0));
    }
    std::vector<core::FolderInfo> ordered = folders_;
    std::sort(ordered.begin(), ordered.end(), [](const core::FolderInfo& left, const core::FolderInfo& right) {
        return left.name < right.name;
    });
    for (const auto& folder : ordered) {
        if (blockedHas(folder.id)) {
            continue;
        }
        auto* item = new QListWidgetItem(pathFor(folder.id), list);
        item->setData(Qt::UserRole, static_cast<qlonglong>(folder.id));
    }
    if (list->count() == 0) {
        setError(galleryStatus_, QStringLiteral("There is nowhere else to move this."));
        galleryStatus_->setVisible(true);
        return false;
    }
    list->setCurrentRow(0);
    for (int row = 0; row < list->count(); ++row) {
        if (list->item(row)->data(Qt::UserRole).toLongLong() == *chosen) {
            list->setCurrentRow(row);
            break;
        }
    }
    list->setMinimumHeight(240);
    layout->addWidget(list);
    dialog.addButton(QStringLiteral("Cancel"), 0, false, QStringLiteral("x"));
    dialog.addButton(action.isEmpty() ? tr("Move") : action, 1, true, QStringLiteral("arrow-right"));
    connect(list, &QListWidget::itemDoubleClicked, &dialog, [&dialog] { dialog.finish(1); });
    if (dialog.run() != 1 || list->currentItem() == nullptr) {
        return false;
    }
    *chosen = list->currentItem()->data(Qt::UserRole).toLongLong();
    return true;
}

int MainWindow::selectedGalleryKind() const {
    // The gallery keeps a current row that is not always the one the user
    // clicked (selection can change without the current index following), so
    // the selection wins whenever the current row is not part of it.
    if (galleryStack_->currentWidget() == detailsTree_) {
        auto* item = detailsTree_->currentItem();
        if (item == nullptr || !item->isSelected()) {
            const auto selected = detailsTree_->selectedItems();
            item = selected.isEmpty() ? nullptr : selected.first();
        }
        return item == nullptr ? -1 : item->data(0, Qt::UserRole + 12).toInt();
    }
    auto* item = iconList_->currentItem();
    if (item == nullptr || !item->isSelected()) {
        const auto selected = iconList_->selectedItems();
        item = selected.isEmpty() ? nullptr : selected.first();
    }
    return item == nullptr ? -1 : item->data(Qt::UserRole + 12).toInt();
}

void MainWindow::activateCurrentItem() {
    if (galleryStack_->currentWidget() == detailsTree_) {
        auto* item = detailsTree_->currentItem();
        if (item == nullptr || !item->isSelected()) {
            const auto selected = detailsTree_->selectedItems();
            item = selected.isEmpty() ? nullptr : selected.first();
        }
        if (item == nullptr) {
            return;
        }
        const int kind = item->data(0, Qt::UserRole + 12).toInt();
        const auto id = item->data(0, Qt::UserRole).toLongLong();
        if (kind == 1) {
            openFolder(-id);
        } else if (kind == 2) {
            openFolder(id);
        } else if (kind == kKindPhone) {
            openPeerBrowser();
        } else if (kind == kKindNetwork) {
            openNetworkById(item->data(0, kNetworkIdRole).toString());
        } else if (kind == kKindRemoteFolder || kind == kKindRemoteFile) {
            activateRemoteEntry(item->data(0, kRemotePathRole).toString(), kind == kKindRemoteFolder);
        } else if (id > 0) {
            beginPlayback(id);
        }
        return;
    }
    auto* item = iconList_->currentItem();
    if (item == nullptr || !item->isSelected()) {
        const auto selected = iconList_->selectedItems();
        item = selected.isEmpty() ? nullptr : selected.first();
    }
    if (item == nullptr) {
        return;
    }
    const int kind = item->data(Qt::UserRole + 12).toInt();
    const auto id = item->data(Qt::UserRole).toLongLong();
    if (kind == 1) {
        openFolder(-id);
    } else if (kind == 2) {
        openFolder(id);
    } else if (kind == kKindPhone) {
        openPeerBrowser();
    } else if (kind == kKindNetwork) {
        openNetworkById(item->data(kNetworkIdRole).toString());
    } else if (kind == kKindRemoteFolder || kind == kKindRemoteFile) {
        activateRemoteEntry(item->data(kRemotePathRole).toString(), kind == kKindRemoteFolder);
    } else if (id > 0) {
        beginPlayback(id);
    }
}

namespace {

int rowRank(const int kind) {
    if (kind == 2 || kind == kKindPhone || kind == kKindNetwork) {
        return 0;
    }
    return kind == 1 || kind == kKindRemoteFolder ? 1 : 2;
}

int compareArrival(const int key, const bool ascending, const qlonglong id, const QString& name,
    const qlonglong size, const qlonglong importedAt, const QListWidgetItem* other) {
    auto textCompare = [](const QString& a, const QString& b) {
        return a.compare(b, Qt::CaseInsensitive);
    };
    auto numberCompare = [](const qlonglong a, const qlonglong b) {
        return a < b ? -1 : (a > b ? 1 : 0);
    };
    int compared = 0;
    switch (key) {
    case 1:
        compared = numberCompare(size, other->data(Qt::UserRole + 6).toLongLong());
        break;
    case 2:
        compared = numberCompare(0, other->data(Qt::UserRole + 7).toLongLong());
        break;
    case 3:
        compared = numberCompare(0, other->data(Qt::UserRole + 8).toLongLong());
        break;
    case 4:
        compared = textCompare(QString(), other->data(Qt::UserRole + 11).toString());
        break;
    case 5:
        compared = textCompare(QString(), other->data(Qt::UserRole + 2).toString());
        break;
    case 6:
        compared = numberCompare(importedAt, other->data(Qt::UserRole + 9).toLongLong());
        break;
    default:
        compared = textCompare(name, other->data(Qt::UserRole + 1).toString());
        break;
    }
    if (compared == 0) {
        compared = numberCompare(id, other->data(Qt::UserRole).toLongLong());
    }
    if (!ascending) {
        compared = -compared;
    }
    return compared;
}

int insertIndex(QListWidget* list, const int wantedRank, const int key, const bool ascending,
    const qlonglong id, const QString& name, const qlonglong size, const qlonglong importedAt) {
    for (int i = 0; i < list->count(); ++i) {
        const int rank = rowRank(list->item(i)->data(Qt::UserRole + 12).toInt());
        if (rank < wantedRank) {
            continue;
        }
        if (rank > wantedRank
            || compareArrival(key, ascending, id, name, size, importedAt, list->item(i)) < 0) {
            return i;
        }
    }
    return list->count();
}

} // namespace

void MainWindow::revealVideo(const qlonglong id, const QString& name, const qlonglong size,
    const qlonglong folderId, const qlonglong importedAt) {
    if (networkMode_) return;
    if (id <= 0 || findListItemById(iconList_, id) != nullptr) {
        return;
    }
    if (galleryListing_) {
        for (const auto& pending : pendingVideos_) {
            if (pending.id == id) {
                return;
            }
        }
        pendingVideos_.push_back(ArrivedVideo{id, name, size, folderId, importedAt});
        return;
    }
    if (!vault_ || !vault_->is_unlocked() || folderId != currentFolderId_) {
        return;
    }
    if (!tagFilterNames_.isEmpty()) {
        return;
    }
    if (!searchText_.isEmpty() && !name.contains(searchText_, Qt::CaseInsensitive)) {
        return;
    }
    placeVideoRow(id, name, size, importedAt);
}

void MainWindow::revealFolder(const qlonglong id, const qlonglong parentId, const QString& name) {
    if (networkMode_) return;
    if (id <= 0 || findListItemById(iconList_, -id) != nullptr) {
        return;
    }
    if (galleryListing_) {
        for (const auto& pending : pendingFolders_) {
            if (pending.id == id) {
                return;
            }
        }
        pendingFolders_.push_back(ArrivedFolder{id, parentId, name});
        return;
    }
    if (!vault_ || !vault_->is_unlocked() || parentId != currentFolderId_) {
        return;
    }
    if (!searchText_.isEmpty() && !name.contains(searchText_, Qt::CaseInsensitive)) {
        return;
    }
    placeFolderRow(id, name);
}

void MainWindow::placeVideoRow(const qlonglong id, const QString& name, const qlonglong size,
    const qlonglong importedAt) {
    const int index = insertIndex(iconList_, 2, sortKey_, sortAscending_, id, name, size, importedAt);
    // Units step down to KB for small files; a 4 KB file used to read "0.00 MB".
    const QString sizeText = compactSize(static_cast<std::uint64_t>(std::max<qlonglong>(0, size)));
    auto* iconItem = new QListWidgetItem();
    iconItem->setData(Qt::UserRole, id);
    iconItem->setData(Qt::UserRole + 1, name);
    iconItem->setData(Qt::UserRole + 5, sizeText);
    iconItem->setData(Qt::UserRole + 6, size);
    iconItem->setData(Qt::UserRole + 9, importedAt);
    iconItem->setData(Qt::UserRole + 12, 0);
    iconItem->setTextAlignment(Qt::AlignHCenter | Qt::AlignTop);
    if (isAudioFileName(name)) {
        const auto label = songLabel(name);
        iconItem->setData(Qt::UserRole + 13, label.first);
        iconItem->setData(Qt::UserRole + 14, label.second);
    }
    iconItem->setToolTip(QStringLiteral("Name:%1\nSize: %2\nCreated:%3")
        .arg(name, sizeText, QDateTime::fromSecsSinceEpoch(importedAt).toLocalTime().toString("yyyy-MM-dd HH:mm:ss")));
    updateIconItemText(iconItem);
    iconList_->insertItem(index, iconItem);

    auto* treeItem = new QTreeWidgetItem();
    treeItem->setText(0, name);
    treeItem->setText(1, sizeText);
    treeItem->setText(2, QStringLiteral("…"));
    treeItem->setText(3, QString());
    treeItem->setData(3, Qt::UserRole, static_cast<qlonglong>(0));
    treeItem->setText(6, QDateTime::fromSecsSinceEpoch(importedAt).toLocalTime().toString("yyyy-MM-dd HH:mm:ss"));
    treeItem->setData(0, Qt::UserRole, id);
    treeItem->setData(0, Qt::UserRole + 6, size);
    treeItem->setData(0, Qt::UserRole + 12, 0);
    treeItem->setToolTip(0, iconItem->toolTip());
    detailsTree_->insertTopLevelItem(std::min(index, detailsTree_->topLevelItemCount()), treeItem);
    galleryCache_->iconRows[id] = iconItem;
    galleryCache_->treeRows[id] = treeItem;
    decorateVisible();
    recountLibrary();
}

void MainWindow::placeFolderRow(const qlonglong id, const QString& name) {
    const int index = insertIndex(iconList_, 1, sortKey_, sortAscending_, -id, name, 0, 0);
    addLibraryEntry(iconList_, detailsTree_, -id, 1, name, QStringLiteral("Folder"));
    if (iconList_->count() > 0 && index < iconList_->count() - 1) {
        iconList_->insertItem(index, iconList_->takeItem(iconList_->count() - 1));
    }
    if (detailsTree_->topLevelItemCount() > 0 && index < detailsTree_->topLevelItemCount() - 1) {
        detailsTree_->insertTopLevelItem(
            index, detailsTree_->takeTopLevelItem(detailsTree_->topLevelItemCount() - 1));
    }
    recountLibrary();
}

void MainWindow::recountLibrary() {
    if (statusCountLabel_ == nullptr || iconList_ == nullptr) {
        return;
    }
    int items = 0;
    qlonglong bytes = 0;
    for (int i = 0; i < iconList_->count(); ++i) {
        const int kind = iconList_->item(i)->data(Qt::UserRole + 12).toInt();
        if (kind == 2) {
            continue;
        }
        ++items;
        if (kind == 0) {
            bytes += iconList_->item(i)->data(Qt::UserRole + 6).toLongLong();
        }
    }
    setFooterSummary(QStringLiteral("%1 items · %2")
        .arg(items)
        .arg(compactSize(static_cast<std::uint64_t>(std::max<qlonglong>(0, bytes)))));
    if (emptyState_ != nullptr) {
        if (items == 0) {
            emptyState_->setText(currentFolderId_ == 0
                ? QStringLiteral("Your vault is empty\nDrop files here or choose + to import.")
                : QStringLiteral("This folder is empty\nDrop files here or use + to add something."));
            emptyState_->show();
            layoutLibraryChrome();
        } else {
            emptyState_->hide();
        }
    }
}

// The footer reports what the user is acting on. Selecting rows must never
// trigger a scan: sizes come from the row data the listing already carries, so
// selecting a folder shows its count, not a recursive total nobody asked for.
QString MainWindow::selectionFooterText() const {
    if (galleryStack_ == nullptr) {
        return {};
    }
    auto* view = qobject_cast<QAbstractItemView*>(galleryStack_->currentWidget());
    if (view == nullptr || view->selectionModel() == nullptr) {
        return {};
    }
    int files = 0;
    int folders = 0;
    qlonglong bytes = 0;
    QSet<int> visitedRows;
    const auto indexes = view->selectionModel()->selectedIndexes();
    for (const auto& index : indexes) {
        // The details tree reports one index per column of the same row.
        if (visitedRows.contains(index.row())) {
            continue;
        }
        visitedRows.insert(index.row());
        const auto first = index.sibling(index.row(), 0);
        const int kind = first.data(Qt::UserRole + 12).toInt();
        if (kind == 0) {
            ++files;
            bytes += first.data(Qt::UserRole + 6).toLongLong();
        } else if (kind == 1) {
            ++folders;
        }
    }
    if (files == 0 && folders == 0) {
        return {};
    }
    const QString size = compactSize(static_cast<std::uint64_t>(std::max<qlonglong>(0, bytes)));
    if (folders == 0) {
        return QStringLiteral("%1 selected · %2").arg(files).arg(size);
    }
    if (files == 0) {
        return QStringLiteral("%1 folder%2 selected · contents not counted")
            .arg(folders)
            .arg(folders == 1 ? QString() : QStringLiteral("s"));
    }
    return QStringLiteral("%1 selected · %2 in files · folder contents not counted")
        .arg(files + folders)
        .arg(size);
}

void MainWindow::setFooterSummary(const QString& summary) {
    footerSummary_ = summary;
    updateSelectionFooter();
}

void MainWindow::updateSelectionFooter() {
    if (statusCountLabel_ == nullptr) {
        return;
    }
    const QString selection = selectionFooterText();
    statusCountLabel_->setText(selection.isEmpty() ? footerSummary_ : selection);
    statusCountLabel_->setToolTip(selection.isEmpty()
        ? QString()
        : QStringLiteral("Selected files only. Subfolder contents are never "
                         "counted, so large libraries stay responsive."));
}

QListWidgetItem* MainWindow::galleryIconItem(const qlonglong id) const {
    const auto found = galleryCache_->iconRows.find(id);
    return found == galleryCache_->iconRows.end() ? nullptr : found->second;
}

QTreeWidgetItem* MainWindow::galleryTreeItem(const qlonglong id) const {
    const auto found = galleryCache_->treeRows.find(id);
    return found == galleryCache_->treeRows.end() ? nullptr : found->second;
}

void MainWindow::rememberGalleryThumbnail(const qlonglong id, const QPixmap& pixmap) {
    // Row QVariant/QIcon copies also own the decoded pixels. Evict ALL owners,
    // not just the map, or scrolling through a vault still retains every tile.
    auto& cache = *galleryCache_;
    const auto old = std::find(cache.thumbOrder.begin(), cache.thumbOrder.end(), id);
    if (old != cache.thumbOrder.end()) cache.thumbOrder.erase(old);
    cache.thumbs[id] = pixmap;
    cache.thumbOrder.push_back(id);
    while (cache.thumbOrder.size() > galleryResidentLimit_) {
        const auto evicted = cache.thumbOrder.front();
        cache.thumbOrder.pop_front();
        cache.thumbs.erase(evicted);
        cache.pdfThumbs.erase(evicted);
        decoratedIds_.erase(evicted);
        if (auto* item = galleryIconItem(evicted)) {
            item->setData(Qt::UserRole + 4, QVariant());
            item->setIcon(QIcon());
        }
        if (auto* item = galleryTreeItem(evicted)) item->setIcon(0, QIcon());
    }
}

void MainWindow::galleryTaskFinished() {
    --galleryTasksInFlight_;
    QTimer::singleShot(0, this, [this] { decorateVisible(); });
}

void MainWindow::decorateVideo(const qlonglong video_id, const QString& name, const quint64 originalSize,
    const bool loadThumbnail) {
    auto applyThumb = [](QListWidgetItem* iconItem, QTreeWidgetItem* treeItem, const QPixmap& source) {
        if (source.isNull()) {
            return;
        }
        const QPixmap tile = source.width() <= 320 && source.height() <= 320
            ? source
            : source.scaled(320, 320, Qt::KeepAspectRatio, Qt::FastTransformation);
        const QPixmap tiny = tile.scaled(32, 32, Qt::KeepAspectRatio, Qt::FastTransformation);
        if (iconItem != nullptr) {
            iconItem->setData(Qt::UserRole + 4, tile);
            iconItem->setIcon(QIcon(tiny));
        }
        if (treeItem != nullptr) {
            treeItem->setIcon(0, QIcon(tiny));
        }
    };
    const auto vault = vault_;
    const auto generation = galleryGeneration_;
    auto presentIdentity = [this, vault, video_id, name, originalSize, applyThumb, generation, loadThumbnail](const FileIdentity& identity) {
        if (generation != galleryGeneration_) {
            return;
        }
        galleryCache_->kinds[video_id] = identity;
        auto* iconItem = galleryIconItem(video_id);
        auto* treeItem = galleryTreeItem(video_id);
        if (iconItem == nullptr && treeItem == nullptr) {
            return;
        }
        if (iconItem != nullptr) {
            iconItem->setData(Qt::UserRole + 15, identity.label);
            iconItem->setData(Qt::UserRole + 16, identity.route);
        }
        // Metadata sorts do not need off-screen decoded previews.
        if (!loadThumbnail && identity.route != 1 && identity.route != 2) {
            if (treeItem) {
                treeItem->setText(2, QString());
                treeItem->setText(4, identity.label);
            }
            return;
        }
        if (identity.route == 0) {
            const QPixmap badge = kindBadge(identity.label, compactSize(originalSize), 320);
            rememberGalleryThumbnail(video_id, badge);
            applyThumb(iconItem, treeItem, badge);
            if (treeItem != nullptr) {
                treeItem->setText(2, QString());
                treeItem->setText(3, QString());
                treeItem->setText(4, identity.label);
            }
            return;
        }
        const bool pdfFile = identity.route == 3;
        if (pdfFile && treeItem != nullptr) {
            treeItem->setText(2, QString());
            treeItem->setText(4, QStringLiteral("PDF"));
        }
        if (pdfFile) {
            const auto cachedThumb = galleryCache_->thumbs.find(video_id);
            if (cachedThumb != galleryCache_->thumbs.end()) {
                applyThumb(iconItem, treeItem, cachedThumb->second);
                return;
            }
            applyThumb(iconItem, treeItem, pdfDocumentPixmap(320));
            if (galleryCache_->pdfThumbs.count(video_id) != 0U || !vault) {
                return;
            }
            galleryCache_->pdfThumbs.insert(video_id);
            auto* thumbWatcher = new QFutureWatcher<QByteArray>(this);
            ++galleryTasksInFlight_;
            connect(thumbWatcher, &QFutureWatcherBase::finished, this,
                [this, video_id, thumbWatcher, applyThumb, generation] {
                    const QByteArray jpeg = thumbWatcher->result();
                    thumbWatcher->deleteLater();
                    galleryTaskFinished();
                    if (generation != galleryGeneration_ || jpeg.isEmpty()) {
                        return;
                    }
                    QPixmap pixmap;
                    if (!pixmap.loadFromData(jpeg, "JPEG")) {
                        return;
                    }
                    const QPixmap tile = pixmap.width() <= 320 && pixmap.height() <= 320
                        ? pixmap
                        : pixmap.scaled(320, 320, Qt::KeepAspectRatio, Qt::FastTransformation);
                    rememberGalleryThumbnail(video_id, tile);
                    auto* iconItem = galleryIconItem(video_id);
                    auto* treeItem = galleryTreeItem(video_id);
                    applyThumb(iconItem, treeItem, tile);
                });
            thumbWatcher->setFuture(QtConcurrent::run(galleryPool_, [vault, video_id] {
                auto stored = vault->thumbnail(video_id);
                if (stored && stored.value().mime == "image/jpeg"
                    && stored.value().width >= 16U && !stored.value().bytes.empty()) {
                    return QByteArray(reinterpret_cast<const char*>(stored.value().bytes.data()),
                        static_cast<int>(stored.value().bytes.size()));
                }
                std::vector<unsigned char> plain;
                std::uint64_t offset = 0;
                constexpr std::size_t kChunk = 1024U * 1024U;
                constexpr std::size_t kMaxPdf = 80U * 1024U * 1024U;
                for (;;) {
                    auto chunk = vault->read_video_range(video_id, offset, kChunk);
                    if (!chunk || chunk.value().empty()) {
                        break;
                    }
                    if (plain.size() + chunk.value().size() > kMaxPdf) {
                        return QByteArray();
                    }
                    plain.insert(plain.end(), chunk.value().begin(), chunk.value().end());
                    offset += static_cast<std::uint64_t>(chunk.value().size());
                    if (chunk.value().size() < kChunk) {
                        break;
                    }
                }
                const QImage page = renderPdfFirstPage(plain, 480);
                if (page.isNull()) {
                    return QByteArray();
                }
                QByteArray encoded;
                QBuffer buffer(&encoded);
                buffer.open(QIODevice::WriteOnly);
                if (!page.save(&buffer, "JPEG", 82) || encoded.size() < 32) {
                    return QByteArray();
                }
                std::vector<unsigned char> jpeg(
                    reinterpret_cast<const unsigned char*>(encoded.constData()),
                    reinterpret_cast<const unsigned char*>(encoded.constData()) + encoded.size());
                (void)vault->store_thumbnail(
                    video_id, jpeg,
                    static_cast<std::uint32_t>(page.width()),
                    static_cast<std::uint32_t>(page.height()));
                return encoded;
            }));
            return;
        }
        if (identity.route == 4) {
            if (treeItem != nullptr) {
                treeItem->setText(2, QString());
                treeItem->setText(4, identity.label);
            }
            const QPixmap badge = textDocumentPixmap(identity.label, 320);
            rememberGalleryThumbnail(video_id, badge);
            applyThumb(iconItem, treeItem, badge);
            return;
        }
        if (identity.route == 5) {
            // A record is text: there is nothing to decode and no thumbnail to
            // generate, so the media columns stay empty and the kind is shown
            // instead. Probing it would only waste a decoder pass on JSON. The
            // plate carries the record's name because the icon grid has no
            // captions, and records would otherwise all look identical.
            if (treeItem != nullptr) {
                treeItem->setText(2, QString());
                treeItem->setText(3, QString());
                treeItem->setText(4, identity.label);
            }
            const QPixmap badge = recordBadge(
                identity.label, name, compactSize(originalSize), 320);
            rememberGalleryThumbnail(video_id, badge);
            applyThumb(iconItem, treeItem, badge);
            return;
        }
        if (loadThumbnail) {
        const auto cachedThumb = galleryCache_->thumbs.find(video_id);
        if (cachedThumb != galleryCache_->thumbs.end()) {
            applyThumb(iconItem, treeItem, cachedThumb->second);
        } else if (vault) {
            auto* thumbWatcher =
                new QFutureWatcher<std::shared_ptr<core::Result<core::ThumbnailInfo>>>(this);
            ++galleryTasksInFlight_;
            connect(thumbWatcher, &QFutureWatcherBase::finished, this,
                [this, video_id, name, originalSize, thumbWatcher, applyThumb, generation] {
                    const auto outcome = *thumbWatcher->result();
                    thumbWatcher->deleteLater();
                    galleryTaskFinished();
                    if (generation != galleryGeneration_) {
                        return;
                    }
                    // Continue the same request chain, never fan one sniff
                    // into concurrent thumbnail AND metadata jobs.
                    decorateVideo(video_id, name, originalSize, false);
                    if (!outcome || outcome.value().bytes.empty()) {
                        return;
                    }
                    auto* iconItem = galleryIconItem(video_id);
                    auto* treeItem = galleryTreeItem(video_id);
                    if (iconItem == nullptr && treeItem == nullptr) {
                        return;
                    }
                    if (outcome.value().mime == "image/x-mvp-note"
                        || outcome.value().mime == "image/x-mvp-empty") {
                        applyThumb(iconItem, treeItem, musicPlaceholder(96));
                        return;
                    }
                    QPixmap pixmap;
                    if (!pixmap.loadFromData(outcome.value().bytes.data(),
                            static_cast<int>(outcome.value().bytes.size()))) {
                        return;
                    }
                    const QPixmap tile = pixmap.width() <= 320 && pixmap.height() <= 320
                        ? pixmap
                        : pixmap.scaled(320, 320, Qt::KeepAspectRatio, Qt::FastTransformation);
                    rememberGalleryThumbnail(video_id, tile);
                    applyThumb(iconItem, treeItem, tile);
                });
            thumbWatcher->setFuture(QtConcurrent::run(galleryPool_, [vault, video_id] {
                auto stored = vault->display_thumbnail(video_id, 320U);
                return std::make_shared<core::Result<core::ThumbnailInfo>>(std::move(stored));
            }));
            return;
        }
        }
        if (!vault) {
            return;
        }
        auto applyMedia = [](QListWidgetItem* iconItem, QTreeWidgetItem* treeItem, const core::MediaInfo& info) {
            const std::int64_t duration = static_cast<std::int64_t>(info.duration_ms);
            const QString durationText = QStringLiteral("%1:%2")
                .arg(duration / 60000)
                .arg((duration / 1000) % 60, 2, 10, QLatin1Char('0'));
            if (iconItem != nullptr) {
                if (duration > 500) {
                    iconItem->setData(Qt::UserRole + 3, durationText);
                }
                iconItem->setData(Qt::UserRole + 7, static_cast<qlonglong>(duration));
                iconItem->setData(Qt::UserRole + 8, pixelCount(info.width, info.height));
                iconItem->setData(Qt::UserRole + 11, QString::fromStdString(info.codec_name));
                if (!info.artist.empty()) {
                    iconItem->setData(Qt::UserRole + 13, QString::fromStdString(info.artist));
                }
                if (!info.title.empty()) {
                    iconItem->setData(Qt::UserRole + 14, QString::fromStdString(info.title));
                }
            }
            if (treeItem != nullptr) {
                treeItem->setText(2, durationText);
                treeItem->setText(3, QStringLiteral("%1 × %2").arg(info.width).arg(info.height));
                treeItem->setData(3, Qt::UserRole, pixelCount(info.width, info.height));
                treeItem->setText(4, QString::fromStdString(info.codec_name));
            }
        };
        const auto cachedMedia = galleryCache_->media.find(video_id);
        if (cachedMedia != galleryCache_->media.end()) {
            const qlonglong durationBefore = iconItem == nullptr
                ? 0 : iconItem->data(Qt::UserRole + 7).toLongLong();
            const qlonglong pixelsBefore = iconItem == nullptr
                ? 0 : iconItem->data(Qt::UserRole + 8).toLongLong();
            const QString codecBefore = iconItem == nullptr
                ? QString() : iconItem->data(Qt::UserRole + 11).toString();
            applyMedia(iconItem, treeItem, cachedMedia->second);
            const bool changed = iconItem != nullptr && (
                iconItem->data(Qt::UserRole + 7).toLongLong() != durationBefore
                || iconItem->data(Qt::UserRole + 8).toLongLong() != pixelsBefore
                || iconItem->data(Qt::UserRole + 11).toString() != codecBefore);
            if (changed && (sortKey_ == 2 || sortKey_ == 3 || sortKey_ == 4)) {
                scheduleGallerySort();
            }
            return;
        }
        auto* mediaWatcher = new QFutureWatcher<std::shared_ptr<core::Result<core::MediaInfo>>>(this);
        ++galleryTasksInFlight_;
        connect(mediaWatcher, &QFutureWatcherBase::finished, this,
            [this, video_id, mediaWatcher, applyMedia, generation] {
                const auto outcome = *mediaWatcher->result();
                mediaWatcher->deleteLater();
                galleryTaskFinished();
                if (generation != galleryGeneration_ || !outcome) {
                    return;
                }
                galleryCache_->media[video_id] = outcome.value();
                auto* iconItem = galleryIconItem(video_id);
                auto* treeItem = galleryTreeItem(video_id);
                if (iconItem == nullptr && treeItem == nullptr) {
                    return;
                }
                const qlonglong durationBefore = iconItem == nullptr
                    ? 0 : iconItem->data(Qt::UserRole + 7).toLongLong();
                const qlonglong pixelsBefore = iconItem == nullptr
                    ? 0 : iconItem->data(Qt::UserRole + 8).toLongLong();
                const QString codecBefore = iconItem == nullptr
                    ? QString() : iconItem->data(Qt::UserRole + 11).toString();
                applyMedia(iconItem, treeItem, outcome.value());
                const bool changed = iconItem != nullptr && (
                    iconItem->data(Qt::UserRole + 7).toLongLong() != durationBefore
                    || iconItem->data(Qt::UserRole + 8).toLongLong() != pixelsBefore
                    || iconItem->data(Qt::UserRole + 11).toString() != codecBefore);
                if (changed && (sortKey_ == 2 || sortKey_ == 3 || sortKey_ == 4)) {
                    scheduleGallerySort();
                }
            });
        mediaWatcher->setFuture(QtConcurrent::run(galleryPool_, [vault, video_id] {
            return std::make_shared<core::Result<core::MediaInfo>>(vault->media_info(video_id));
        }));
    };
    const auto knownKind = galleryCache_->kinds.find(video_id);
    if (knownKind != galleryCache_->kinds.end()) {
        presentIdentity(knownKind->second);
        return;
    }
    auto* sniffWatcher = new QFutureWatcher<FileIdentity>(this);
    ++galleryTasksInFlight_;
    connect(sniffWatcher, &QFutureWatcherBase::finished, this, [this, sniffWatcher, presentIdentity] {
        const FileIdentity identity = sniffWatcher->result();
        sniffWatcher->deleteLater();
        galleryTaskFinished();
        presentIdentity(identity);
    });
    sniffWatcher->setFuture(QtConcurrent::run(galleryPool_, [vault, video_id, name] {
        return identityForVideo(vault, video_id, name);
    }));
}

void MainWindow::paintGalleryBatch() {
    if (iconList_ == nullptr || detailsTree_ == nullptr
        || galleryPaintGeneration_ != galleryGeneration_) {
        return;
    }
    iconList_->setUpdatesEnabled(false);
    detailsTree_->setUpdatesEnabled(false);
    // Paint the first screen promptly, then avoid hundreds of full relayouts.
    const int kBatch = galleryQueueIndex_ == 0 ? 48 : 512;
    int made = 0;
    while (made < kBatch && galleryQueueIndex_ < galleryQueue_.size()) {
        const PendingGalleryVideo& video = galleryQueue_[galleryQueueIndex_++];
        const QString sizeText = compactSize(
            static_cast<std::uint64_t>(std::max<qlonglong>(0, video.size)));
        const QString created = QDateTime::fromSecsSinceEpoch(video.importedAt)
            .toLocalTime()
            .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        const QString tip = QStringLiteral("Name:%1\nSize: %2\nTags:%3\nCreated:%4")
            .arg(video.name, sizeText, video.tags, created);

        auto* iconItem = new QListWidgetItem(iconList_);
        iconItem->setData(Qt::UserRole, static_cast<qlonglong>(video.id));
        iconItem->setData(Qt::UserRole + 1, video.name);
        iconItem->setData(Qt::UserRole + 2, video.tags);
        iconItem->setData(Qt::UserRole + 5, sizeText);
        iconItem->setData(Qt::UserRole + 6, static_cast<qlonglong>(video.size));
        iconItem->setData(Qt::UserRole + 9, static_cast<qlonglong>(video.importedAt));
        iconItem->setData(Qt::UserRole + 12, 0);
        iconItem->setTextAlignment(Qt::AlignHCenter | Qt::AlignTop);
        if (isAudioFileName(video.name)) {
            const auto label = songLabel(video.name);
            iconItem->setData(Qt::UserRole + 13, label.first);
            iconItem->setData(Qt::UserRole + 14, label.second);
        }
        iconItem->setToolTip(tip);
        updateIconItemText(iconItem);

        auto* treeItem = new QTreeWidgetItem(detailsTree_);
        treeItem->setText(0, video.name);
        treeItem->setText(1, sizeText);
        treeItem->setText(2, QStringLiteral("…"));
        treeItem->setText(3, QString());
        treeItem->setData(3, Qt::UserRole, static_cast<qlonglong>(0));
        treeItem->setText(5, video.tags);
        treeItem->setToolTip(5, video.tags);
        treeItem->setData(0, Qt::UserRole + 6, static_cast<qlonglong>(video.size));
        treeItem->setText(6, created);
        treeItem->setData(0, Qt::UserRole, static_cast<qlonglong>(video.id));
        treeItem->setData(0, Qt::UserRole + 12, 0);
        treeItem->setToolTip(0, tip);
        galleryCache_->iconRows[video.id] = iconItem;
        galleryCache_->treeRows[video.id] = treeItem;
        ++made;
    }
    const bool more = galleryQueueIndex_ < galleryQueue_.size();
    if (!more) {
        galleryQueue_.clear();
        galleryQueueIndex_ = 0;
        sortGalleryItems();
        showGallerySortIndicator();
        galleryListing_ = false;
        // Rows exist now, so a post-move selection and any pending cut can be
        // drawn onto them.
        applyPendingSelection();
        applyCutDimming();
    }
    iconList_->setUpdatesEnabled(true);
    detailsTree_->setUpdatesEnabled(true);
    if (!more) {
        const auto videos = pendingVideos_;
        const auto folders = pendingFolders_;
        pendingVideos_.clear();
        pendingFolders_.clear();
        for (const auto& folder : folders) {
            revealFolder(folder.id, folder.parentId, folder.name);
        }
        for (const auto& video : videos) {
            revealVideo(video.id, video.name, video.size, video.folderId, video.importedAt);
        }
    }
    const auto generation = galleryPaintGeneration_;
    QTimer::singleShot(0, this, [this, generation, more] {
        if (generation != galleryPaintGeneration_) {
            return;
        }
        decorateVisible();
        if (more) {
            paintGalleryBatch();
        }
    });
}

void MainWindow::decorateVisible() {
    if (iconList_ == nullptr || detailsTree_ == nullptr || galleryStack_ == nullptr) {
        return;
    }
    if (networkMode_) {
        decorateCloudVisible();
        return;
    }
    // Bound queued work too; completions pump the next visible rows.
    if (galleryTasksInFlight_ >= 4 || !vault_ || !vault_->is_unlocked()) return;
    if (contentStack_ && pages_ && contentStack_->currentWidget() != pages_) return;
    const bool details = galleryStack_->currentWidget() == detailsTree_;
    QAbstractItemView* view = details
        ? static_cast<QAbstractItemView*>(detailsTree_)
        : static_cast<QAbstractItemView*>(iconList_);
    if (view->viewport() == nullptr) {
        return;
    }
    const int count = details ? detailsTree_->topLevelItemCount() : iconList_->count();
    if (count <= 0) {
        return;
    }
    int columns = 1;
    if (!details && iconList_->viewMode() == QListView::IconMode) {
        const int gridWidth = std::max(1, iconList_->gridSize().width());
        columns = std::max(1, view->viewport()->width() / gridWidth);
    }
    const QModelIndex top = view->indexAt(QPoint(4, 4));
    const QModelIndex bottom = view->indexAt(
        QPoint(4, std::max(0, view->viewport()->height() - 4)));
    int first = top.isValid() ? top.row() : 0;
    int last = bottom.isValid() ? bottom.row() : first;
    if (!top.isValid()) {
        first = 0;
        const int rowHeight = details
            ? std::max(1, detailsTree_->sizeHintForRow(0))
            : std::max(1, iconList_->gridSize().height());
        const int rows = std::max(1, view->viewport()->height() / rowHeight);
        last = std::min(count - 1, rows * columns + columns);
    } else {
        if (last < first) {
            last = first;
        }
        if (!bottom.isValid()) {
            const int rowHeight = details
                ? std::max(1, detailsTree_->sizeHintForRow(0))
                : std::max(1, iconList_->gridSize().height());
            const int rows = std::max(1, view->viewport()->height() / rowHeight);
            last = std::min(count - 1, first + rows * columns);
        }
        first = std::max(0, first - columns);
        last = std::min(count - 1, last + columns * 2);
    }

    // Keep at least one viewport plus the prefetch rows on large/HiDPI
    // monitors, otherwise visible rows continuously evict one another.
    galleryResidentLimit_ = std::max<std::size_t>(128, static_cast<std::size_t>(last - first + 1));
    int started = 0;
    constexpr int kCap = 16;
    auto consider = [&](const qlonglong id, const QString& name, const quint64 size, const int kind,
        const bool thumbnail = true) {
        if (started >= kCap || galleryTasksInFlight_ >= 4 || kind != 0 || id <= 0) {
            return;
        }
        auto& requested = thumbnail ? decoratedIds_ : metadataRequested_;
        if (!requested.insert(static_cast<std::int64_t>(id)).second) {
            return;
        }
        metadataRequested_.insert(id);
        decorateVideo(id, name, size, thumbnail);
        ++started;
    };
    for (int index = first; index <= last && started < kCap; ++index) {
        if (details) {
            auto* item = detailsTree_->topLevelItem(index);
            if (item == nullptr) {
                continue;
            }
            const qlonglong id = item->data(0, Qt::UserRole).toLongLong();
            quint64 size = 0;
            if (auto* icon = findListItemById(iconList_, id)) {
                size = static_cast<quint64>(icon->data(Qt::UserRole + 6).toULongLong());
            }
            consider(id, item->text(0), size, item->data(0, Qt::UserRole + 12).toInt());
        } else {
            auto* item = iconList_->item(index);
            if (item == nullptr) {
                continue;
            }
            consider(
                item->data(Qt::UserRole).toLongLong(),
                item->data(Qt::UserRole + 1).toString(),
                static_cast<quint64>(item->data(Qt::UserRole + 6).toULongLong()),
                item->data(Qt::UserRole + 12).toInt());
        }
    }
    const bool probeLibrary = sortKey_ == 2 || sortKey_ == 3 || sortKey_ == 4;
    const bool moreVisible = last > first && started >= kCap;
    if (probeLibrary && started < kCap && galleryTasksInFlight_ < 4) {
        const int libraryCount = iconList_->count();
        int scanned = 0;
        while (started < kCap && galleryTasksInFlight_ < 4 && libraryCount > 0 && scanned < libraryCount) {
            const int index = sortProbeCursor_ % libraryCount;
            ++sortProbeCursor_;
            ++scanned;
            auto* item = iconList_->item(index);
            if (item == nullptr) {
                continue;
            }
            consider(
                item->data(Qt::UserRole).toLongLong(),
                item->data(Qt::UserRole + 1).toString(),
                static_cast<quint64>(item->data(Qt::UserRole + 6).toULongLong()),
                item->data(Qt::UserRole + 12).toInt(), false);
        }
    }
    if (moreVisible || (probeLibrary && started > 0)) {
        const auto generation = galleryPaintGeneration_;
        QTimer::singleShot(probeLibrary ? 30 : 0, this, [this, generation] {
            if (generation != galleryPaintGeneration_) {
                return;
            }
            decorateVisible();
        });
    }
}

void MainWindow::refreshGallery() {
    if (cloudState_) {
        if (cloudState_->cancel) cloudState_->cancel->store(true);
        ++cloudState_->generation;
        cloudState_->rows.clear();
        cloudState_->queue.clear();
        cloudState_->queued.clear();
        cloudState_->inFlight.clear();
        cloudState_->loadedOrder.clear();
    }
    if (galleryCache_->previewStop) galleryCache_->previewStop->store(true);
    galleryCache_->pendingPreview.clear();
    galleryCache_->openAfterPreview = false;
    galleryCache_->previewDocument.reset();
    if (pluginFolder_) {
        return;  // the folder owns the view until Back
    }
    // Invalidate callbacks before deleting any rows, including error paths.
    const auto generation = ++galleryGeneration_;
    galleryPaintGeneration_ = generation;
    galleryCache_->iconRows.clear();
    galleryCache_->treeRows.clear();
    galleryCache_->thumbs.clear();
    galleryCache_->thumbOrder.clear();
    galleryCache_->pdfThumbs.clear();
    decoratedIds_.clear();
    metadataRequested_.clear();
    galleryListing_ = true;
    galleryQueue_.clear();
    galleryQueueIndex_ = 0;
    detailsTree_->clear();
    iconList_->clear();
    if (emptyState_ != nullptr) {
        emptyState_->hide();
    }
    if (galleryStatus_ != nullptr && galleryStatus_->property("problem").toBool()) {
        showStatus({}, false);
    }
    if (!vault_ || !vault_->is_unlocked()) {
        folders_.clear();
        rebuildBreadcrumb();
        rebuildFolderTree();
        galleryListing_ = false;
        return;
    }
    if (networkMode_) {
        for (const auto& location : loadNetworkLocations()) {
            if (location.id != activeNetworkId_) continue;
            rebuildBreadcrumb();
            rebuildFolderTree();
            cloudState_->showingVaults = false;
            networkBrowser_->setLocation(location, activeNetworkPassword_, activeNetworkPath_);
            renderNetworkGallery();
            return;
        }
        leaveNetworkMode();
    }
    auto listed = vault_->list_folders();
    if (!listed) {
        setError(galleryStatus_, vaultErrorText(listed.error()));
        galleryStatus_->setVisible(true);
        pendingSelection_.clear();
        galleryListing_ = false;
        return;
    }
    folders_ = std::move(listed.value());
    // The templates folder is a store, not a place in the library. Dropping it here keeps it
    // out of every view built from folders_ -- the grid, the tree, the breadcrumb and search
    // -- so a template never appears as a file.
    templateFolderId_ = 0;
    for (auto entry = folders_.begin(); entry != folders_.end();) {
        if (isTemplateFolderName(QString::fromStdString(entry->name))) {
            templateFolderId_ = entry->id;
            entry = folders_.erase(entry);
        } else {
            ++entry;
        }
    }
    bool open = currentFolderId_ == 0;
    std::int64_t parentOfOpen = 0;
    for (const auto& folder : folders_) {
        if (folder.id == currentFolderId_) {
            open = true;
            parentOfOpen = folder.parent_id;
            break;
        }
    }
    if (!open) {
        currentFolderId_ = 0;
        parentOfOpen = 0;
    }
    rebuildBreadcrumb();
    rebuildFolderTree();
    QVector<QPair<qlonglong, QString>> childFolders;
    for (const auto& folder : folders_) {
        if (folder.parent_id == currentFolderId_) {
            childFolders.append(qMakePair(
                static_cast<qlonglong>(folder.id), QString::fromStdString(folder.name)));
        }
    }
    const auto openId = currentFolderId_;
    const auto vault = vault_;
    auto* watcher = new QFutureWatcher<std::vector<core::VideoInfo>>(this);
    connect(watcher, &QFutureWatcherBase::finished, this,
        [this, generation, vault, watcher, openId, parentOfOpen, childFolders]() mutable {
        if (generation != galleryGeneration_ || vault_ != vault
            || !vault_->is_unlocked()) {
            // A newer refresh superseded this snapshot (e.g. a delete landed
            // mid-list); publishing it would resurrect removed videos.
            if (generation == galleryGeneration_) {
                galleryListing_ = false;
                galleryQueue_.clear();
                galleryQueueIndex_ = 0;
            }
            watcher->deleteLater();
            return;
        }
        std::vector<core::VideoInfo> videos = watcher->result();
        for (const auto& extra : pendingVideos_) {
            const bool known = std::any_of(videos.begin(), videos.end(),
                [&extra](const core::VideoInfo& video) { return video.id == extra.id; });
            if (known) {
                continue;
            }
            core::VideoInfo info;
            info.id = extra.id;
            info.display_name = extra.name.toUtf8().toStdString();
            info.original_size = static_cast<std::uint64_t>(std::max<qlonglong>(0, extra.size));
            info.folder_id = extra.folderId;
            info.imported_at = static_cast<std::uint64_t>(std::max<qlonglong>(0, extra.importedAt));
            videos.push_back(std::move(info));
        }
        pendingVideos_.clear();
        for (const auto& extra : pendingFolders_) {
            const bool known = std::any_of(childFolders.begin(), childFolders.end(),
                [&extra](const QPair<qlonglong, QString>& child) { return child.first == extra.id; });
            if (!known && extra.parentId == openId) {
                childFolders.append(qMakePair(extra.id, extra.name));
            }
        }
        pendingFolders_.clear();
        if (explorer_) explorer_->populate(videos);
        int folderCount = 0;
        if (openId != 0) {
            addLibraryEntry(iconList_, detailsTree_, parentOfOpen, 2,
                QStringLiteral(".."), QStringLiteral("Up"));
            ++folderCount;
        } else if (peerLinked()) {
            const QString phone = shareServer_->peer()->name();
            if (searchText_.isEmpty() || phone.contains(searchText_, Qt::CaseInsensitive)) {
                addLibraryEntry(iconList_, detailsTree_, 0, kKindPhone, phone,
                    QStringLiteral("Phone · shared with you"), phoneFolderPixmap());
                ++folderCount;
            }
        }
        // Shared roots are navigation targets. Keep the vault item id at zero
        // and route by the saved location id, even when display names coincide.
        if (openId == 0) {
            const QPixmap cloud(QStringLiteral(":/arke/place-cloud.png"));
            for (const auto& location : loadNetworkLocations()) {
                if (!location.name.contains(searchText_, Qt::CaseInsensitive)) continue;
                addLibraryEntry(iconList_, detailsTree_, 0, kKindNetwork, location.name,
                    tr("Network"), cloud, location.id);
                ++folderCount;
                if (galleryCache_->space.contains(location.id)) {
                    const auto space = galleryCache_->space.value(location.id);
                    updateShareSpace(location.id, space.first, space.second);
                }
                // Never prompt for credentials while painting the library root.
                QString password;
                if (!lookupNetworkPassword(location, &password)) continue;
                auto* spaceWatcher = new QFutureWatcher<RemoteListing>(this);
                connect(spaceWatcher, &QFutureWatcherBase::finished, this,
                    [this, spaceWatcher, generation, location, id = location.id] {
                        const auto result = spaceWatcher->result();
                        spaceWatcher->deleteLater();
                        if (galleryGeneration_ != generation || !result.error.isEmpty() || networkMode_
                            || !vault_ || !vault_->is_unlocked()) return;
                        if (result.vaultManager) {
                            auto& group = cloudState_->servers[id];
                            group.location = location;
                            group.names = result.vaultNames;
                            group.encrypted = result.encryptedKeys;
                            group.owner = result.canManage;
                            for (const auto& key : group.sessions.keys())
                                if (!group.names.contains(key)) revokeVaultSession(location, group.sessions.take(key));
                            updateVaultList(id);
                        }
                        updateShareSpace(id, result.used, result.available);
                    });
                spaceWatcher->setFuture(QtConcurrent::run([location, password] {
                    return listRemoteDirectory(location, {}, password);
                }));
            }
        }
        for (const auto& child : childFolders) {
            if (!searchText_.isEmpty()
                && !child.second.contains(searchText_, Qt::CaseInsensitive)) {
                continue;
            }
            addLibraryEntry(iconList_, detailsTree_, -child.first, 1,
                child.second, QStringLiteral("Folder"));
            ++folderCount;
        }
        const int realFolders = folderCount - (openId != 0 ? 1 : 0);
        std::vector<core::VideoInfo> visible;
        visible.reserve(videos.size());
        for (const auto& video : videos) {
            if (video.folder_id != openId) {
                continue;
            }
            bool tag_matches = tagFilterNames_.isEmpty();
            if (!tag_matches) {
                for (const auto& tag : video.tags) {
                    if (tagFilterNames_.contains(QString::fromStdString(tag), Qt::CaseInsensitive)) {
                        tag_matches = true;
                        break;
                    }
                }
            }
            if (!tag_matches) {
                continue;
            }
            bool search_matches = searchText_.isEmpty();
            if (!search_matches) {
                for (const auto& tag : video.tags) {
                    if (QString::fromStdString(tag).contains(searchText_, Qt::CaseInsensitive)) {
                        search_matches = true;
                        break;
                    }
                }
                if (!search_matches && QString::fromStdString(video.display_name)
                        .contains(searchText_, Qt::CaseInsensitive)) {
                    search_matches = true;
                }
            }
            if (!search_matches) {
                continue;
            }
            visible.push_back(video);
        }
        std::uint64_t total_bytes = 0U;
        for (const auto& video : visible) {
            total_bytes += video.original_size;
        }
        const int sortKey = sortKey_;
        const bool ascending = sortAscending_;
        std::stable_sort(visible.begin(), visible.end(), [sortKey, ascending](const core::VideoInfo& left, const core::VideoInfo& right) {
            int compared = 0;
            switch (sortKey) {
            case 1:
                compared = left.original_size < right.original_size
                    ? -1
                    : (left.original_size > right.original_size ? 1 : 0);
                break;
            case 5: {
                const QString a = QString::fromStdString(left.tags.empty() ? std::string() : left.tags.front());
                const QString b = QString::fromStdString(right.tags.empty() ? std::string() : right.tags.front());
                compared = a.compare(b, Qt::CaseInsensitive);
                break;
            }
            case 6:
                compared = left.imported_at < right.imported_at
                    ? -1
                    : (left.imported_at > right.imported_at ? 1 : 0);
                break;
            default:
                compared = QString::fromStdString(left.display_name).compare(
                    QString::fromStdString(right.display_name), Qt::CaseInsensitive);
                break;
            }
            if (compared == 0) {
                compared = left.id < right.id ? -1 : (left.id > right.id ? 1 : 0);
            }
            return ascending ? compared < 0 : compared > 0;
        });
        galleryQueue_.clear();
        galleryQueueIndex_ = 0;
        galleryQueue_.reserve(visible.size());
        for (const auto& video : visible) {
            PendingGalleryVideo row;
            row.id = video.id;
            row.name = QString::fromStdString(video.display_name);
            row.size = video.original_size;
            row.importedAt = static_cast<std::int64_t>(video.imported_at);
            for (std::size_t i = 0U; i < video.tags.size(); ++i) {
                if (i > 0U) {
                    row.tags += QStringLiteral(", ");
                }
                row.tags += QString::fromStdString(video.tags[i]);
            }
            galleryQueue_.push_back(std::move(row));
        }
        decoratedIds_.clear();
        sortProbeCursor_ = 0;
        galleryPaintGeneration_ = generation;
        detailsTree_->setSortingEnabled(false);
        showGallerySortIndicator();
        const bool libraryEmpty = visible.empty() && realFolders == 0;
        if (emptyState_ != nullptr) {
            if (libraryEmpty) {
                if (!tagFilterNames_.isEmpty() || !searchText_.isEmpty()) {
                    emptyState_->setText(QStringLiteral("No matches\nTry a different name or clear the tag filter."));
                } else if (openId == 0) {
                    emptyState_->setText(QStringLiteral(
                        "Your vault is empty\nDrop files here or choose + to import."));
                } else {
                    emptyState_->setText(QStringLiteral("This folder is empty\nDrop files here or use + to add something."));
                }
                emptyState_->show();
                layoutLibraryChrome();
            } else {
                emptyState_->hide();
            }
        }
        setFooterSummary(QStringLiteral("%1 items · %2")
            .arg(visible.size() + realFolders)
            .arg(compactSize(static_cast<std::uint64_t>(std::max<qlonglong>(0, total_bytes)))));
        watcher->deleteLater();
        paintGalleryBatch();
        offerPluginSearchRow();
        // The first layout after unlock could paint rows before their final
        // geometry was known, so the opening screen stayed wrong until the first
        // selection forced a repaint. Lay out and repaint once the batch lands.
        if (iconList_ != nullptr) {
            iconList_->doItemsLayout();
            iconList_->viewport()->update();
        }
        if (detailsTree_ != nullptr) {
            detailsTree_->doItemsLayout();
            detailsTree_->viewport()->update();
        }
    });
    watcher->setFuture(QtConcurrent::run([vault] {
        auto videos = vault->list_videos();
        if (!videos) {
            return std::vector<core::VideoInfo>{};
        }
        return videos.value();
    }));
}

std::int64_t MainWindow::selectedVideoId() const {
    // Same rule as selectedGalleryKind: the selection is the truth, the current
    // row only when it is part of it. Enter/F2 used to act on a stale row.
    if (galleryStack_->currentWidget() == detailsTree_) {
        auto* item = detailsTree_->currentItem();
        if (item == nullptr || !item->isSelected()) {
            const auto selected = detailsTree_->selectedItems();
            item = selected.isEmpty() ? nullptr : selected.first();
        }
        if (item == nullptr || item->data(0, Qt::UserRole + 12).toInt() != 0) {
            return -1;
        }
        return item->data(0, Qt::UserRole).toLongLong();
    }
    auto* item = iconList_->currentItem();
    if (item == nullptr || !item->isSelected()) {
        const auto selected = iconList_->selectedItems();
        item = selected.isEmpty() ? nullptr : selected.first();
    }
    if (item == nullptr || item->data(Qt::UserRole + 12).toInt() != 0) {
        return -1;
    }
    return item->data(Qt::UserRole).toLongLong();
}

void MainWindow::embedPlayer() {
    if (playerWindow_ == nullptr || contentStack_ == nullptr) {
        return;
    }
    playerWindow_->prepareDock();
    if (contentStack_->indexOf(playerWindow_) < 0) {
        contentStack_->addWidget(playerWindow_);
    }
    fadeStack(contentStack_, playerWindow_);
    // Play at the size the app already has: opening a file must not maximize,
    // fullscreen or otherwise change the window state behind the user's back.
    playerWindow_->show();
    playerWindow_->repaintFrame();
    update();
    playerWindow_->setFocus();
}

void MainWindow::popPlayer() {
    if (playerWindow_ == nullptr || contentStack_ == nullptr) {
        return;
    }
    if (contentStack_->indexOf(playerWindow_) >= 0) {
        // Hide first: removing a visible child leaves its last painted frame in
        // the stack's backing store, so the old picture stays on screen beside
        // the new window.
        playerWindow_->hide();
        contentStack_->removeWidget(playerWindow_);
        fadeStack(contentStack_, pages_);
        if (QWidget* current = contentStack_->currentWidget()) current->update();
        contentStack_->update();
    }
    // Blank the embedded surface before it becomes a top-level window: whatever
    // the old viewport still holds must not look like a second video. A photo
    // has no worker republishing frames, so it keeps its pixels.
    if (!playerWindow_->isPhotoViewer()) playerWindow_->clearSurface();
    if (playerWindow_->isPhotoViewer()) playerWindow_->detach();
    else playerWindow_->presentViewer(this);
}

void MainWindow::embedPdf() {
    if (pdfWindow_ == nullptr || contentStack_ == nullptr) {
        return;
    }
    pdfWindow_->prepareDock();
    if (contentStack_->indexOf(pdfWindow_) < 0) {
        contentStack_->addWidget(pdfWindow_);
    }
    fadeStack(contentStack_, pdfWindow_);
    pdfWindow_->show();
    pdfWindow_->setFocus();
}

void MainWindow::popPdf() {
    if (pdfWindow_ == nullptr || contentStack_ == nullptr) {
        return;
    }
    contentStack_->removeWidget(pdfWindow_);
    if (pages_ != nullptr) {
        fadeStack(contentStack_, pages_);
    }
    pdfWindow_->detach();
}

void MainWindow::restoreGalleryFocus() {
    if (galleryStack_ == nullptr || contentStack_ == nullptr || pages_ == nullptr) {
        return;
    }
    if (contentStack_->currentWidget() != pages_) {
        return;
    }
    const bool details = galleryStack_->currentWidget() == detailsTree_;
    QAbstractItemView* view = details
        ? static_cast<QAbstractItemView*>(detailsTree_)
        : static_cast<QAbstractItemView*>(iconList_);
    if (view == nullptr) {
        return;
    }
    if (!view->currentIndex().isValid() && view->model() != nullptr
        && view->model()->rowCount() > 0) {
        view->setCurrentIndex(view->model()->index(0, 0));
    }
    view->setFocus(Qt::OtherFocusReason);
}

void MainWindow::beginPlayback(const std::int64_t video_id, const QString& fallbackTitle,
                               std::shared_ptr<CloudDocument> cloud) {
    const auto sourceVault = cloud ? cloud->vault : vault_;
    if (!vault_ || !vault_->is_unlocked() || video_id < 0) {
        return;
    }
    QString title = fallbackTitle;
    int index = 0;
    int count = 0;
    bool hasPrevious = false;
    bool hasNext = false;
    const bool details = galleryStack_ != nullptr && galleryStack_->currentWidget() == detailsTree_;
    const int items = cloud ? 0 : details
        ? (detailsTree_ != nullptr ? detailsTree_->topLevelItemCount() : 0)
        : (iconList_ != nullptr ? iconList_->count() : 0);
    int found = -1;
    for (int i = 0; i < items; ++i) {
        const qlonglong id = details
            ? detailsTree_->topLevelItem(i)->data(0, Qt::UserRole).toLongLong()
            : iconList_->item(i)->data(Qt::UserRole).toLongLong();
        if (id == video_id) {
            found = i;
            title = details
                ? detailsTree_->topLevelItem(i)->text(0)
                : iconList_->item(i)->data(Qt::UserRole + 1).toString();
            break;
        }
    }
    count = items;
    if (found >= 0) {
        index = found + 1;
        hasPrevious = found > 0;
        hasNext = found + 1 < items;
    }
    if (title.isEmpty()) {
        title = QStringLiteral("Video");
    }
    FileIdentity identity;
    if (!cloud && galleryCache_ != nullptr) {
        const auto known = galleryCache_->kinds.find(video_id);
        if (known != galleryCache_->kinds.end()) {
            identity = known->second;
        }
    }
    if (identity.label.isEmpty()) {
        identity = identityForVideo(sourceVault, video_id, title);
        if (!cloud && galleryCache_ != nullptr) {
            galleryCache_->kinds[video_id] = identity;
        }
    }
    if (identity.route == 4) {
        beginText(video_id, title, cloud);
        return;
    }
    if (identity.route == 0) {
        showNotice(cloud ? tr("No internal viewer for this format. Right-click and choose Open with system app.") : tr("This format is not supported."));
        return;
    }
    if (!closeText()) {
        return;
    }
    const bool stillImage = identity.route == 1 && (
        identity.label.compare(QStringLiteral("Jpeg"), Qt::CaseInsensitive) == 0
        || identity.label.compare(QStringLiteral("Jpg"), Qt::CaseInsensitive) == 0
        || identity.label.compare(QStringLiteral("Png"), Qt::CaseInsensitive) == 0
        || identity.label.compare(QStringLiteral("Gif"), Qt::CaseInsensitive) == 0
        || identity.label.compare(QStringLiteral("Bmp"), Qt::CaseInsensitive) == 0
        || identity.label.compare(QStringLiteral("Webp"), Qt::CaseInsensitive) == 0
        || identity.label.compare(QStringLiteral("Tif"), Qt::CaseInsensitive) == 0
        || identity.label.compare(QStringLiteral("Tiff"), Qt::CaseInsensitive) == 0);
    if (stillImage) {
        closePdf();
        auto applyClip = [&](PlayerWindow* window) {
            window->setProperty("vaultOwner", cloud ? vaultNavigationId() : QString());
            window->setProperty("cloudPlayback", bool(cloud));
            window->setProperty("cloudEntryPath", cloud ? cloud->entry.path : QString());
            window->presentClip(title, index, count, hasPrevious, hasNext);
        };
        if (playerWindow_ != nullptr) {
            playerWindow_->playStill(sourceVault, video_id);
            applyClip(playerWindow_);
            if (playerWindow_->isDetached()) {
                playerWindow_->raise();
                playerWindow_->activateWindow();
            } else {
                embedPlayer();
            }
            return;
        }
        auto* window = new PlayerWindow(sourceVault, video_id, title, contentStack_, true);
        window->setAttribute(Qt::WA_DeleteOnClose);
        connect(window, &PlayerWindow::windowClosed, this, [this, window] {
            if (contentStack_ != nullptr && contentStack_->currentWidget() == window && pages_ != nullptr) {
                fadeStack(contentStack_, pages_);
            }
        });
        connect(window, &QDialog::destroyed, this,
            [this, window] {
                if (playerWindow_ == window) {
                    playerWindow_ = nullptr;
                }
                QTimer::singleShot(0, this, [this] { restoreGalleryFocus(); });
            });
        connect(window, &PlayerWindow::detachRequested, this, [this] { popPlayer(); });
        connect(window, &PlayerWindow::dockRequested, this, [this] { embedPlayer(); });
        connect(window, &PlayerWindow::previousRequested, this, [this] { stepPlayback(-1); });
        connect(window, &PlayerWindow::nextRequested, this, [this] { stepPlayback(1); });
        playerWindow_ = window;
        applyClip(window);
        embedPlayer();
        return;
    }
    if (identity.route == 5) {
        // A record opens in the editor rather than a player, so previous/next
        // neighbours do not apply: records have no playback order.
        beginRecord(video_id, title, cloud);
        return;
    }
    if (identity.route == 2) {
        closePdf();
        beginMusic(video_id, cloud);
        return;
    }
    if (identity.route == 3) {
        beginPdf(video_id, title, hasPrevious, hasNext, cloud);
        return;
    }
    closePdf();
    if (musicWindow_ != nullptr) {
        musicWindow_->pauseForVideo();
    }

    auto applyClip = [&](PlayerWindow* window) {
        window->setProperty("vaultOwner", cloud ? vaultNavigationId() : QString());
            window->setProperty("cloudPlayback", bool(cloud));
        window->setProperty("cloudEntryPath", cloud ? cloud->entry.path : QString());
        window->presentClip(title, index, count, hasPrevious, hasNext);
    };
    if (playerWindow_ != nullptr) {
        playerWindow_->playVideo(sourceVault, video_id);
        applyClip(playerWindow_);
        if (playerWindow_->isDetached()) playerWindow_->presentViewer(this);
        else embedPlayer();
        return;
    }
    auto* window = new PlayerWindow(sourceVault, video_id, title, contentStack_);
    window->setAttribute(Qt::WA_DeleteOnClose);
    connect(window, &PlayerWindow::windowClosed, this, [this, window] {
        if (contentStack_ != nullptr && contentStack_->currentWidget() == window && pages_ != nullptr) {
            fadeStack(contentStack_, pages_);
        }
    });
    connect(window, &QDialog::destroyed, this,
        [this, window] {
            if (playerWindow_ == window) {
                playerWindow_ = nullptr;
            }
            // The gallery was hidden while the player had the stack, so Qt
            // cannot hand focus back to it. Put it back on the selected item.
            QTimer::singleShot(0, this, [this] { restoreGalleryFocus(); });
        });
    connect(window, &PlayerWindow::detachRequested, this, [this] { popPlayer(); });
    connect(window, &PlayerWindow::dockRequested, this, [this] { embedPlayer(); });
    connect(window, &PlayerWindow::previousRequested, this, [this] { stepPlayback(-1); });
    connect(window, &PlayerWindow::nextRequested, this, [this] { stepPlayback(1); });
    connect(window, &PlayerWindow::playbackFinished, this, [this] { stepPlayback(1); });
    playerWindow_ = window;
    applyClip(window);
    embedPlayer();
}

void MainWindow::closePdf() {
    if (pdfWindow_ == nullptr) {
        return;
    }
    auto* dying = pdfWindow_;
    pdfWindow_ = nullptr;
    if (contentStack_ != nullptr) {
        const bool showing = contentStack_->currentWidget() == dying;
        contentStack_->removeWidget(dying);
        if (showing && pages_ != nullptr) {
            fadeStack(contentStack_, pages_);
        }
    }
    dying->close();
}

void MainWindow::beginPdf(
    const std::int64_t video_id,
    const QString& title,
    const bool previous,
    const bool next, std::shared_ptr<CloudDocument> cloud) {
    if (!vault_ || !vault_->is_unlocked() || video_id <= 0) {
        return;
    }
    if (playerWindow_ != nullptr) {
        auto* dying = playerWindow_;
        playerWindow_ = nullptr;
        if (contentStack_ != nullptr) {
            contentStack_->removeWidget(dying);
        }
        dying->close();
    }
    if (pdfWindow_ == nullptr) {
        auto* window = new PdfWindow(contentStack_);
        window->setAttribute(Qt::WA_DeleteOnClose);
        connect(window, &QObject::destroyed, this, [this, window] {
                if (pdfWindow_ == window) {
                pdfWindow_ = nullptr;
                if (contentStack_ != nullptr && pages_ != nullptr && playerWindow_ == nullptr) {
                    fadeStack(contentStack_, pages_);
                }
            }
            QTimer::singleShot(0, this, [this] { restoreGalleryFocus(); });
        });
        connect(window, &PdfWindow::closeRequested, this, [this] { closePdf(); });
        connect(window, &PdfWindow::detachRequested, this, [this] { popPdf(); });
        connect(window, &PdfWindow::dockRequested, this, [this] { embedPdf(); });
        pdfWindow_ = window;
    }
    pdfWindow_->setProperty("vaultOwner", cloud ? vaultNavigationId() : QString());
    pdfWindow_->setProperty("cloudPlayback", bool(cloud));
    pdfWindow_->setProperty("cloudEntryPath", cloud ? cloud->entry.path : QString());
    pdfWindow_->openDocument(cloud ? cloud->vault : vault_, video_id, title);
    pdfWindow_->setNeighbors(previous, next);
    if (pdfWindow_->isDetached()) {
        pdfWindow_->raise();
        pdfWindow_->activateWindow();
        return;
    }
    if (contentStack_ != nullptr && contentStack_->indexOf(pdfWindow_) < 0) {
        contentStack_->addWidget(pdfWindow_);
    }
    if (contentStack_ != nullptr) {
        fadeStack(contentStack_, pdfWindow_);
    }
    pdfWindow_->show();
    pdfWindow_->setFocus();
}

MusicWindow* MainWindow::ensureMusicPlayer() {
    if (musicWindow_ != nullptr) {
        return musicWindow_;
    }
    auto* const bar = MusicWindow::shared(centralWidget());
    const bool wasVisible = bar->isVisible();
    if (bar->parentWidget() != centralWidget()) {
        bar->setParent(centralWidget());
    }
    if (auto* column = qobject_cast<QVBoxLayout*>(centralWidget()->layout())) {
        column->addWidget(bar);
    }
    musicWindow_ = bar;
    connect(bar, &QObject::destroyed, this, [this, bar] {
        if (musicWindow_ == bar) musicWindow_ = nullptr;
    });
    // Opening Music is navigation, not a play/stop command. An existing queue
    // stays visible; a newly created footer stays hidden until Play is chosen.
    bar->setVisible(wasVisible || bar->queueSize() > 0);
    return bar;
}

void MainWindow::beginMusic(const std::int64_t video_id, std::shared_ptr<CloudDocument> cloud) {
    if (!vault_ || !vault_->is_unlocked() || video_id <= 0) {
        return;
    }
    closePdf();
    if (playerWindow_ != nullptr) {
        auto* dying = playerWindow_;
        playerWindow_ = nullptr;
        dying->close();
    }
    const bool details = galleryStack_ != nullptr && galleryStack_->currentWidget() == detailsTree_;
    const int items = cloud ? 0 : details
        ? (detailsTree_ != nullptr ? detailsTree_->topLevelItemCount() : 0)
        : (iconList_ != nullptr ? iconList_->count() : 0);
    std::vector<MusicTrack> queue;
    int start = 0;
    for (int i = 0; i < items; ++i) {
        const int kind = details
            ? detailsTree_->topLevelItem(i)->data(0, Qt::UserRole + 12).toInt()
            : iconList_->item(i)->data(Qt::UserRole + 12).toInt();
        const qlonglong id = details
            ? detailsTree_->topLevelItem(i)->data(0, Qt::UserRole).toLongLong()
            : iconList_->item(i)->data(Qt::UserRole).toLongLong();
        const QString name = details
            ? detailsTree_->topLevelItem(i)->text(0)
            : iconList_->item(i)->data(Qt::UserRole + 1).toString();
        bool audio = isAudioFileName(name);
        if (!audio && galleryCache_ != nullptr) {
            const auto knownKind = galleryCache_->kinds.find(static_cast<std::int64_t>(id));
            audio = knownKind != galleryCache_->kinds.end() && knownKind->second.route == 2;
        }
        if (kind != 0 || id <= 0 || !audio) {
            continue;
        }
        if (id == video_id) {
            start = static_cast<int>(queue.size());
        }
        queue.push_back(MusicTrack{id, name});
    }
    if (queue.empty()) {
        queue.push_back(MusicTrack{video_id, cloud ? cloud->entry.name : QStringLiteral("Audio")});
    }
    auto* const window = ensureMusicPlayer();
    const bool arriving = !window->isVisible();
    window->playQueue(cloud ? cloud->vault : vault_, queue, start);
    window->show();
    if (arriving) {
        slideInBar(window);
    }
}

void MainWindow::stepPlayback(const int delta) {
    if ((playerWindow_ && playerWindow_->property("cloudPlayback").toBool())
        || (pdfWindow_ && pdfWindow_->property("cloudPlayback").toBool())) {
        stepCloudPlayback(delta);
        return;
    }
    const std::int64_t current = playerWindow_ != nullptr
        ? playerWindow_->videoId()
        : (pdfWindow_ != nullptr ? pdfWindow_->documentId() : -1);
    if (current < 0 || delta == 0) {
        return;
    }
    const bool details = galleryStack_ != nullptr && galleryStack_->currentWidget() == detailsTree_;
    const int items = details
        ? (detailsTree_ != nullptr ? detailsTree_->topLevelItemCount() : 0)
        : (iconList_ != nullptr ? iconList_->count() : 0);
    QVector<qlonglong> files;
    int found = -1;
    for (int i = 0; i < items; ++i) {
        const int kind = details
            ? detailsTree_->topLevelItem(i)->data(0, Qt::UserRole + 12).toInt()
            : iconList_->item(i)->data(Qt::UserRole + 12).toInt();
        const qlonglong id = details
            ? detailsTree_->topLevelItem(i)->data(0, Qt::UserRole).toLongLong()
            : iconList_->item(i)->data(Qt::UserRole).toLongLong();
        if (kind != 0 || id <= 0) {
            continue;
        }
        if (id == current) {
            found = files.size();
        }
        files.append(id);
    }
    if (files.isEmpty() || found < 0) {
        return;
    }
    const bool shuffle = playerWindow_ != nullptr && playerWindow_->shuffleOn();
    const bool repeatAll = playerWindow_ != nullptr && playerWindow_->repeatMode() == 1;
    int target = found;
    if (shuffle && files.size() > 1) {
        int pick = QRandomGenerator::global()->bounded(files.size() - 1);
        if (pick >= found) {
            ++pick;
        }
        target = pick;
    } else {
        target = found + (delta > 0 ? 1 : -1);
        if (target < 0 || target >= files.size()) {
            if (!repeatAll) {
                return;
            }
            target = delta > 0 ? 0 : files.size() - 1;
        }
    }
    const qlonglong nextId = files.at(target);
    if (nextId == current && playerWindow_ != nullptr) {
        playerWindow_->restartFromStart();
        return;
    }
    beginPlayback(nextId);
}

void MainWindow::beginRemoveSelected(const bool ask) {
    if (!vault_ || !vault_->is_unlocked() || batchBusy_) {
        return;
    }
    setError(galleryStatus_, {});
    const auto ids = selectedVideoIds();
    if (ids.empty()) {
        setError(galleryStatus_, QStringLiteral("Select one or more items to remove."));
        return;
    }
    if (ask) {
        InWindowSheet confirm(this);
        confirm.setTitle(QStringLiteral("Remove items"));
        confirm.setMessage(QStringLiteral("Remove %1 item(s) from the vault? This cannot be undone.")
            .arg(ids.size()));
        confirm.addButton(QStringLiteral("Cancel"), 0, false, QStringLiteral("x"));
        confirm.addButton(QStringLiteral("Remove"), 1, true, QStringLiteral("trash"));
        if (confirm.run() != 1) {
            return;
        }
    }
    batchBusy_ = true;
    batchLabel_ = QStringLiteral("Removing");
    const auto vault = vault_;
    const auto shared_ids = std::make_shared<std::vector<std::int64_t>>(ids);
    importButton_->setEnabled(false);
    importFolderButton_->setEnabled(false);
    settingsButton_->setEnabled(false);
    showStatus(QStringLiteral("Removing…"), false);
    progressBar_->setRange(0, 1000);
    progressBar_->setValue(0);
    progressBar_->show();
    // Run on the batch worker thread; progress/completion arrive as queued
    // signals so the UI stays fully responsive during the removal.
    QMetaObject::invokeMethod(batchWorker_,
        [worker = batchWorker_, vault, ids = std::move(shared_ids)] {
            worker->removeVideos(ids, vault);
        },
        Qt::QueuedConnection);
}

void MainWindow::beginChangePassword() {
    if (!vault_ || !vault_->is_unlocked()) {
        return;
    }
    setError(galleryStatus_, {});

    InWindowSheet dialog(this);
    dialog.setTitle(QStringLiteral("Change vault password"));
    auto* current = new QLineEdit();
    current->setEchoMode(QLineEdit::Password);
    current->setPlaceholderText(QStringLiteral("Current password"));
    auto* next = new QLineEdit();
    next->setEchoMode(QLineEdit::Password);
    next->setPlaceholderText(QStringLiteral("New password"));
    auto* confirmation = new QLineEdit();
    confirmation->setEchoMode(QLineEdit::Password);
    confirmation->setPlaceholderText(QStringLiteral("Confirm new password"));
    auto* profile = new QComboBox();
    profile->addItem(QStringLiteral("Balanced — 256 MiB, 3 iterations"));
    profile->addItem(QStringLiteral("High security — 512 MiB, 4 iterations"));
    dialog.body()->addWidget(current);
    addCapsLockHint(current, dialog.body());
    dialog.body()->addWidget(next);
    addCapsLockHint(next, dialog.body());
    dialog.body()->addWidget(confirmation);
    addCapsLockHint(confirmation, dialog.body());
    dialog.body()->addWidget(profile);
    dialog.addButton(QStringLiteral("Cancel"), 0, false, QStringLiteral("x"));
    dialog.addButton(QStringLiteral("Change"), 1, true);
    if (dialog.run() != 1) {
        return;
    }
    if (next->text() != confirmation->text()) {
        setError(galleryStatus_, QStringLiteral("The new password confirmation does not match."));
        return;
    }

    const auto vault = vault_;
    // Both passwords move into locked buffers and both fields are emptied
    // before the (slow) re-key starts.
    auto current_text = std::make_shared<core::Secret>();
    auto next_text = std::make_shared<core::Secret>();
    auto capturedCurrent = takeSecretFromLineEdit(current);
    auto capturedNext = takeSecretFromLineEdit(next);
    confirmation->clear();
    if (!capturedCurrent || !capturedNext) {
        setError(galleryStatus_, QStringLiteral(
            "A password could not be held in protected memory. Try a shorter one."));
        return;
    }
    *current_text = std::move(*capturedCurrent);
    *next_text = std::move(*capturedNext);
    const auto parameters = selectedParameters(profile->currentIndex());

    importButton_->setEnabled(false);
    importFolderButton_->setEnabled(false);
    settingsButton_->setEnabled(false);
    showStatus(QStringLiteral("Changing password…"), false);
    adminWatcher_ = new QFutureWatcher<std::shared_ptr<core::Result<bool>>>(this);
    connect(adminWatcher_, &QFutureWatcherBase::finished, this, [this] { finishChangePassword(); });
    adminWatcher_->setFuture(QtConcurrent::run([vault, current_text, next_text, parameters] {
        auto result = vault->change_password(*current_text, *next_text, parameters);
        if (result.has_value()) {
            // Re-seal the sync state under the new password but keep the package
            // key, so packages already on the server stay readable.
            const auto root = vault->root_path();
            // Same conversion as the settings page: u8string() is char8_t
            // under C++20 on GCC, so go through data()/size().
            const auto utf8 = root.u8string();
            const QString folder = QString::fromUtf8(
                reinterpret_cast<const char*>(utf8.data()), int(utf8.size()));
            (void)sync::resealForPasswordChange(sync::stateDirectoryFor(folder),
                                                *current_text, *next_text);
        }
        // The core wipes its own copies; these holders are wiped here on every
        // path (success, failure and the reseal exception path).
        current_text->wipe();
        next_text->wipe();
        return std::make_shared<core::Result<bool>>(std::move(result));
    }));
}

void MainWindow::finishChangePassword() {
    auto* completed = adminWatcher_;
    adminWatcher_ = nullptr;
    const auto outcome = *completed->result();
    completed->deleteLater();
    importButton_->setEnabled(true);
    importFolderButton_->setEnabled(true);
    settingsButton_->setEnabled(true);
    if (!outcome) {
        const QString message =
            QString::fromUtf8(core::user_message(outcome.error().code).data());
        setError(galleryStatus_, message);
        return;
    }
    showStatus(QStringLiteral("Password changed."), false);
}

void MainWindow::setBusy(const bool busy) {
    createButton_->setEnabled(!busy);
    unlockButton_->setEnabled(!busy);
    unlockButton_->setText(busy && pages_->currentWidget() == loginPage_
        ? QStringLiteral("Unlocking…") : QStringLiteral("Unlock vault"));
    createButton_->setText(busy && pages_->currentWidget() == setupPage_
        ? QStringLiteral("Creating…") : QStringLiteral("Create vault"));
    setupPage_->setEnabled(!busy);
    loginPage_->setEnabled(!busy);
    if (busy) {
        setCursor(Qt::WaitCursor);
    } else {
        unsetCursor();
    }
}

void MainWindow::showSetup() {
    setError(setupError_, {});
    fadeStack(pages_, setupPage_);
    setupPassword_->clear();
    setupConfirmation_->clear();
    loginPassword_->clear();
    setupLocation_->setFocus();
}

void MainWindow::showLogin(const std::filesystem::path& path) {
    setError(loginError_, {});
    if (!path.empty()) {
        loginLocation_->setText(QDir::toNativeSeparators(textFromPath(path)));
    }
    if (privacyBanner_ != nullptr) {
        // A privacy screen is not a lock. Say so, name who still has access,
        // and keep the way out one click away.
        privacyBanner_->setVisible(privacyScreenActive_);
        if (privacyScreenActive_) {
            const QString who = peerLinked() ? shareServer_->peer()->name()
                                             : QStringLiteral("the connected device");
            privacyBannerText_->setText(QStringLiteral(
                "Privacy screen: the vault is NOT locked. Its keys are still in "
                "memory and %1 can still read and copy this library. Lock fully "
                "to wipe them and stop sharing.").arg(who));
        }
    }
    setupPassword_->clear();
    setupConfirmation_->clear();
    fadeStack(pages_, loginPage_);
    loginPassword_->clear();
    if (loginLocation_->text().trimmed().isEmpty()) loginLocation_->setFocus();
    else loginPassword_->setFocus();
}

void MainWindow::showUnlocked() {
    if (pluginMusic_) pluginMusic_->setVault(vault_);
    if (!vault_ || !vault_->is_unlocked()) {
        return;
    }
    privacyScreenActive_ = false;
    if (privacyBanner_ != nullptr) {
        privacyBanner_->hide();
    }
    // Show only the vault's folder name. The full path used to sit here and
    // leaked the storage location in every screenshot and on a shared screen;
    // it stays available as a tooltip for the person at the machine.
    const auto rootText = textFromPath(vault_->root_path());
    const auto leaf = QDir(rootText).dirName();
    unlockedLocation_->setText(
        QStringLiteral("Vault: %1").arg(leaf.isEmpty() ? rootText : leaf));
    unlockedLocation_->setToolTip(rootText);
    if (networkMode_) leaveNetworkMode();
    if (networkPanel_ != nullptr) networkPanel_->reload();
    fadeStack(pages_, unlockedPage_);
    resetAutoLock();
    tagFilterNames_.clear();
    {
        const QSignalBlocker blocker(tagFilterButton_);
        tagFilterButton_->setTags({});
    }
    searchText_.clear();
    searchEdit_->clear();
    refreshTagFilter();
    refreshGallery();
    flushExternalImports();
    // The first layout pass runs against the pre-show geometry and can inherit
    // the icon-mode item sizes, which left the opening screen wrong until the
    // user selected something. Re-run layout once the event loop has settled.
    QTimer::singleShot(0, this, [this] {
        layoutLibraryChrome();
        if (iconList_ != nullptr) {
            iconList_->doItemsLayout();
            iconList_->viewport()->update();
        }
        if (detailsTree_ != nullptr) {
            detailsTree_->doItemsLayout();
            detailsTree_->viewport()->update();
        }
        update();
    });
    configureUpdateChecks();
}

void MainWindow::ensureShareServer() {
    if (shareServer_) {
        return;
    }
    shareServer_ = std::make_unique<ShareServer>();
    shareServer_->setOnRunning([this](bool sharing) {
        if (shareButton_ != nullptr) {
            shareButton_->setToolTip(sharing
                ? QStringLiteral("Sharing…")
                : QStringLiteral("Share this vault on Wi-Fi over an encrypted connection. "
                                 "The phone must enter the vault password. Locking this PC does not stop sharing."));
            shareButton_->setText(sharing ? QStringLiteral("Sharing") : QStringLiteral("Connect"));
            shareButton_->setProperty("sharing", sharing);
            shareButton_->style()->unpolish(shareButton_);
            shareButton_->style()->polish(shareButton_);
        }
    });
    shareServer_->setLinkApprover(this, [this](const QString& phone, std::function<void(bool)> answer) {
        approvePeer(phone, std::move(answer));
    });
    shareServer_->setOnPeerChanged([this] { peerChanged(); });
}

void MainWindow::approvePeer(const QString& phone, std::function<void(bool)> answer) {
    if (!vault_ || !vault_->is_unlocked()) {
        answer(false);
        return;
    }
    if (pendingPeerAnswer_) {
        answer(false);
        return;
    }
    pendingPeerAnswer_ = std::move(answer);
    auto* veil = new QWidget(this);
    veil->setObjectName(QStringLiteral("approvalVeil"));
    veil->setAttribute(Qt::WA_StyledBackground, true);
    veil->setStyleSheet(QStringLiteral(
        "QWidget#approvalVeil { background: rgba(0, 0, 0, 150); }"
        "QFrame#approvalCard { background: #161618; border-radius: 16px; }"
        "QLabel { color: white; background: transparent; }"
        "QLabel#approvalBody { color: #8e8e93; }"
        "QPushButton#approvalAllow { background: #2672c8; color: white; border: none;"
        "  border-radius: 12px; min-height: 36px; padding: 0 18px; font-weight: 600; }"
        "QPushButton#approvalDecline { background: transparent; color: #ff6b6b; border: none;"
        "  min-height: 36px; padding: 0 12px; }"));
    veil->setGeometry(rect());
    auto* outer = new QVBoxLayout(veil);
    outer->addStretch(1);
    auto* card = new QFrame(veil);
    card->setObjectName(QStringLiteral("approvalCard"));
    card->setFixedWidth(440);
    auto* column = new QVBoxLayout(card);
    column->setContentsMargins(22, 18, 22, 18);
    column->setSpacing(12);
    auto* title = new QLabel(QStringLiteral("Accept connection"), card);
    title->setStyleSheet(QStringLiteral("font: 600 16px \"Segoe UI\";"));
    auto* body = new QLabel(QStringLiteral(
        "\"%1\" wants to swap libraries with this PC.\n\n"
        "The phone will see your library and can copy from it. Its library opens here, "
        "in this window. Nobody can change or remove the other's files.").arg(phone), card);
    body->setObjectName(QStringLiteral("approvalBody"));
    body->setWordWrap(true);
    auto* row = new QHBoxLayout();
    auto* decline = new QPushButton(QStringLiteral("Decline"), card);
    icons::withText(decline, QStringLiteral("x"));
    decline->setObjectName(QStringLiteral("approvalDecline"));
    decline->setCursor(Qt::PointingHandCursor);
    auto* allow = new QPushButton(QStringLiteral("Allow"), card);
    icons::withText(allow, QStringLiteral("check"));
    allow->setObjectName(QStringLiteral("approvalAllow"));
    allow->setCursor(Qt::PointingHandCursor);
    row->addStretch(1);
    row->addWidget(decline);
    row->addWidget(allow);
    column->addWidget(title);
    column->addWidget(body);
    column->addLayout(row);
    outer->addWidget(card, 0, Qt::AlignHCenter);
    outer->addStretch(1);
    connect(allow, &QPushButton::clicked, this, [this] { finishPeerApproval(true); });
    connect(decline, &QPushButton::clicked, this, [this] { finishPeerApproval(false); });
    QTimer::singleShot(55000, veil, [this] { finishPeerApproval(false); });
    approvalVeil_ = veil;
    veil->show();
    veil->raise();
    QApplication::alert(this);
}

void MainWindow::finishPeerApproval(const bool allow) {
    if (pendingPeerAnswer_) {
        auto answer = std::move(pendingPeerAnswer_);
        pendingPeerAnswer_ = nullptr;
        answer(allow);
    }
    if (approvalVeil_ != nullptr) {
        auto* veil = approvalVeil_;
        approvalVeil_ = nullptr;
        veil->deleteLater();
    }
}

bool MainWindow::peerLinked() const {
    return shareServer_ && shareServer_->peer()->linked();
}

void MainWindow::peerChanged() {
    const bool linked = peerLinked();
    if (!linked) {
        dismissPeerBrowser();
    }
    // The privacy screen was only hiding the library. With the phone gone there
    // is nothing left to share, so finish the lock instead of leaving the keys
    // in memory behind a lock screen nobody is using.
    if (!linked && privacyScreenActive_ && vault_ && vault_->is_unlocked()) {
        privacyScreenActive_ = false;
        if (privacyBanner_ != nullptr) {
            privacyBanner_->hide();
        }
        if (shareServer_) {
            shareServer_->setLocalVault(nullptr);
        }
        vault_->lock();
        vault_.reset();
        syncKeys_.wipe();
        return;
    }
    if (!vault_ || !vault_->is_unlocked()) {
        return;
    }
    if (currentFolderId_ == 0) {
        refreshGallery();
    }
    if (!batchBusy_) {
        setError(galleryStatus_, linked
            ? QStringLiteral("Swapped libraries with %1. Its library is the phone folder in Library.")
                  .arg(shareServer_->peer()->name())
            : QStringLiteral("The phone's library is no longer shared."));
        galleryStatus_->setVisible(true);
    }
}

void MainWindow::openPeerBrowser() {
    if (!peerLinked() || contentStack_ == nullptr) {
        setError(galleryStatus_, QStringLiteral("The phone is no longer connected."));
        galleryStatus_->setVisible(true);
        refreshGallery();
        return;
    }
    if (peerBrowser_ == nullptr) {
        peerBrowser_ = new PeerBrowser(shareServer_->peer(), contentStack_);
        peerBrowser_->setOnCopy([this](std::shared_ptr<PeerCopyPlan> plan) {
            beginCopyFromPeer(std::move(plan));
        });
        peerBrowser_->setOnUnlink([this] {
            if (shareServer_) {
                shareServer_->unlinkPeer();
            }
        });
        peerBrowser_->setOnBack([this] { closePeerBrowser(); });
        auto* opened = peerBrowser_;
        connect(opened, &QObject::destroyed, this, [this, opened] {
            if (peerBrowser_ == opened) {
                peerBrowser_ = nullptr;
            }
        });
    }
    if (contentStack_->indexOf(peerBrowser_) < 0) {
        contentStack_->addWidget(peerBrowser_);
    }
    fadeStack(contentStack_, peerBrowser_);
}

void MainWindow::closePeerBrowser() {
    if (peerBrowser_ == nullptr || contentStack_ == nullptr || pages_ == nullptr) {
        return;
    }
    if (contentStack_->currentWidget() == peerBrowser_) {
        fadeStack(contentStack_, pages_);
    }
}

void MainWindow::dismissPeerBrowser() {
    if (peerBrowser_ == nullptr) {
        return;
    }
    auto* closing = peerBrowser_;
    peerBrowser_ = nullptr;
    if (contentStack_ != nullptr) {
        const bool showing = contentStack_->currentWidget() == closing;
        contentStack_->removeWidget(closing);
        if (showing && pages_ != nullptr) {
            fadeStack(contentStack_, pages_);
        }
    }
    closing->close();
}

void MainWindow::enqueueCloudTransfer(const QString& title, const QString& direction,
    const QString& source, const QString& destination,
    std::function<RemoteTransferOutcome(const TransferControl&, const TransferProgressFn&)> run,
    std::function<void()> onDone) {
    TransferJob job;
    job.id = transferSerial_++;
    job.kind = TransferJob::Kind::Cloud;
    job.title = title.isEmpty() ? tr("Cloud transfer") : title;
    job.direction = direction;
    job.source = source;
    job.destination = destination;
    job.stop = std::make_shared<std::atomic_bool>(false);
    job.paused = std::make_shared<std::atomic_bool>(false);
    if (!cloudState_->vaultKey.isEmpty()) job.vaults.insert(vaultNavigationId());
    job.run = std::move(run);
    job.onDone = std::move(onDone);
    job.retryable = true;
    job.state = TransferJob::Waiting;
    transfers_.push_back(std::move(job));
    if (transfersButton_ != nullptr) transfersButton_->show();
    showTransfers();
    pumpPeerCopies();
}

void MainWindow::scheduleTransfersRefresh() {
    if (transferRefreshTimer_ != nullptr && !transferRefreshTimer_->isActive())
        transferRefreshTimer_->start();
}

void MainWindow::applyTransferProgress(const quint64 id, const TransferProgress& progress) {
    for (auto& job : transfers_) {
        if (job.id != id) continue;
        if (job.state != TransferJob::Running && job.state != TransferJob::Paused) break;
        job.currentFile = progress.currentFile;
        job.filesDone = progress.filesDone;
        job.filesTotal = progress.filesTotal;
        job.bytesDone = progress.bytesDone;
        job.bytesTotal = progress.bytesTotal;
        if (job.bytesTotal > 0) {
            job.percent = static_cast<int>(std::clamp<qint64>(
                (job.bytesDone * 100) / job.bytesTotal, 0, 99));
        } else if (job.filesTotal > 0) {
            job.percent = static_cast<int>(std::clamp<qint64>(
                (static_cast<qint64>(job.filesDone) * 100) / job.filesTotal, 0, 99));
        }
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (job.startedAt == 0) {
            job.startedAt = now;
            job.lastAt = now;
            job.lastBytes = job.bytesDone;
        } else if (now - job.lastAt >= 200) {
            const qint64 elapsed = std::max<qint64>(1, now - job.lastAt);
            const qint64 delta = std::max<qint64>(0, job.bytesDone - job.lastBytes);
            job.speedBps = (delta * 1000) / elapsed;
            job.lastAt = now;
            job.lastBytes = job.bytesDone;
        }
        scheduleTransfersRefresh();
        break;
    }
}

void MainWindow::finishCloudTransfer(const quint64 id, const RemoteTransferOutcome& outcome) {
    for (auto& job : transfers_) {
        if (job.id != id) continue;
        const bool canceled = (job.stop && job.stop->load()) || outcome.canceled;
        if (canceled) {
            job.state = TransferJob::Canceled;
        } else if (!outcome.ok) {
            job.state = TransferJob::Failed;
            job.error = outcome.error.isEmpty() ? tr("The transfer failed.") : outcome.error;
        } else {
            job.state = TransferJob::Done;
            job.percent = 100;
            if (job.bytesTotal > 0) job.bytesDone = job.bytesTotal;
            if (job.filesTotal > 0) job.filesDone = job.filesTotal;
            job.speedBps = 0;
        }
        job.currentFile.clear();
        if (outcome.authRequired && networkMode_ && (job.vaults.isEmpty() || job.vaults.contains(vaultNavigationId())))
            emit networkBrowser_->signInRequested();
        if (job.state == TransferJob::Done) {
            showStatus(tr("%1 complete: %2").arg(job.direction, job.title), false);
            if (job.onDone) job.onDone();
        } else if (job.state == TransferJob::Failed) {
            showStatus(job.error, true);
        }
        if (job.state == TransferJob::Done || (job.state == TransferJob::Failed && networkMode_))
            refreshGallery();
        break;
    }
    scheduleTransfersRefresh();
    pumpPeerCopies();
}

void MainWindow::beginCloudRename(const RemoteEntry& entry) {
    if (!networkMode_ || entry.path.isEmpty()) return;
    InWindowSheet prompt(this);
    prompt.setTitle(tr("Rename"));
    prompt.setMessage(tr("Name"));
    prompt.addTextEntry(QLineEdit::Normal, entry.name, QStringLiteral("Name"));
    prompt.addButton(tr("Cancel"), 0, false, QStringLiteral("x"));
    prompt.addButton(tr("Rename"), 1, true, QStringLiteral("pencil"));
    if (prompt.run() != 1) return;
    const QString newName = prompt.text().trimmed();
    if (newName.isEmpty() || newName == entry.name) return;
    if (newName.contains('/') || newName.contains('\\') || newName.contains(':')
        || newName == QStringLiteral(".") || newName == QStringLiteral("..")
        || newName.endsWith('.') || newName.endsWith(' ')) {
        showStatus(tr("Choose a name without path separators."), true);
        return;
    }
    const auto location = networkBrowser_->location();
    const QString password = activeNetworkPassword_;
    const QString parent = entry.path.contains('/')
        ? entry.path.left(entry.path.lastIndexOf('/')) : QString();
    const QString target = parent.isEmpty() ? newName : parent + QLatin1Char('/') + newName;
    enqueueCloudTransfer(entry.name, tr("Rename"), activeNetworkName_ + QStringLiteral(" / ") + entry.path,
        activeNetworkName_ + QStringLiteral(" / ") + target,
        [location, password, entry, parent, newName](const TransferControl& control,
                const TransferProgressFn& progress) {
            return moveRemoteEntry(location, password, entry, parent, newName, control, progress);
        });
}

void MainWindow::beginCloudSaveAs(const RemoteEntry& entry) {
    if (!networkMode_ || entry.directory) return;
    const QString destination = WindowFilePicker::getSaveFileName(this, tr("Save file"), entry.name);
    if (destination.isEmpty()) return;
    const auto location = networkBrowser_->location();
    const QString password = activeNetworkPassword_;
    const QString remoteLabel = activeNetworkName_ + (activeNetworkPath_.isEmpty()
        ? QString() : QStringLiteral(" / ") + activeNetworkPath_);
    enqueueCloudTransfer(entry.name, tr("Download"), remoteLabel, destination,
        [location, password, entry, destination](const TransferControl& control,
                const TransferProgressFn& progress) {
            return saveRemoteFile(location, password, entry, destination, control, progress);
        });
}

void MainWindow::beginCloudSystemOpen(const RemoteEntry& entry) {
    if (!networkMode_ || entry.directory) return;
    const auto location = networkBrowser_->location();
    const QString password = activeNetworkPassword_;
    const QString dir = networkCacheDirectory(location.id);
    QString name = QFileInfo(entry.name).fileName();
    if (name.isEmpty() || name == QStringLiteral(".") || name == QStringLiteral(".."))
        name = QStringLiteral("download");
    const QString destination = QDir(dir).filePath(name);
    const QString remoteLabel = activeNetworkName_ + (activeNetworkPath_.isEmpty()
        ? QString() : QStringLiteral(" / ") + activeNetworkPath_);
    enqueueCloudTransfer(entry.name, tr("Download"), remoteLabel, destination,
        [location, password, entry, destination](const TransferControl& control,
                const TransferProgressFn& progress) {
            return saveRemoteFile(location, password, entry, destination, control, progress);
        },
        [destination] {
            QDesktopServices::openUrl(QUrl::fromLocalFile(destination));
        });
}

void MainWindow::beginCopyFromPeer(std::shared_ptr<PeerCopyPlan> plan) {
    if (!vault_ || !vault_->is_unlocked() || !peerLinked() || !plan) {
        return;
    }
    if (auto listed = vault_->list_folders(); listed) {
        folders_ = std::move(listed.value());
    }
    std::int64_t destination = currentFolderId_;
    if (!chooseFolder(QStringLiteral("Copy into"), {}, &destination)) {
        return;
    }
    plan->destination = destination;
    plan->stop = std::make_shared<std::atomic_bool>(false);
    TransferJob job;
    job.id = transferSerial_++;
    job.kind = TransferJob::Kind::Peer;
    job.direction = tr("Copy");
    job.source = plan->phone;
    job.destination = tr("Local vault");
    job.plan = std::move(plan);
    job.stop = job.plan->stop;
    job.filesTotal = static_cast<int>(job.plan->files.size());
    job.bytesTotal = static_cast<qint64>(job.plan->total_bytes);
    const int files = job.filesTotal;
    job.title = files == 1 && !job.plan->files.empty()
        ? job.plan->files.front().name
        : QStringLiteral("%1 from %2").arg(files).arg(job.plan->phone);
    job.state = TransferJob::Waiting;
    transfers_.push_back(std::move(job));
    if (transfersButton_ != nullptr) transfersButton_->show();
    showTransfers();
    pumpPeerCopies();
}

void MainWindow::pumpPeerCopies() {
    if (!vault_ || !vault_->is_unlocked()) {
        scheduleTransfersRefresh();
        return;
    }
    const auto active = [](const TransferJob& job) {
        return job.state == TransferJob::Running || job.state == TransferJob::Paused;
    };
    if (std::any_of(transfers_.begin(), transfers_.end(), active)) {
        scheduleTransfersRefresh();
        return;
    }
    auto next = std::find_if(transfers_.begin(), transfers_.end(), [](const TransferJob& job) {
        return job.state == TransferJob::Waiting;
    });
    if (next == transfers_.end()) {
        if (progressBar_ != nullptr && !batchBusy_) progressBar_->hide();
        scheduleTransfersRefresh();
        return;
    }
    if (next->stop && next->stop->load()) {
        next->state = TransferJob::Canceled;
        next->plan.reset();
        scheduleTransfersRefresh();
        pumpPeerCopies();
        return;
    }
    if (next->kind == TransferJob::Kind::Peer) {
        if (batchBusy_ || peerCopyActive_ || !peerLinked() || !next->plan || !shareServer_) {
            scheduleTransfersRefresh();
            return;
        }
        next->state = TransferJob::Running;
        next->percent = 0;
        next->currentFile.clear();
        next->startedAt = QDateTime::currentMSecsSinceEpoch();
        next->lastAt = next->startedAt;
        next->lastBytes = 0;
        batchBusy_ = true;
        peerCopyActive_ = true;
        batchLabel_ = QStringLiteral("Copying");
        importButton_->setEnabled(false);
        importFolderButton_->setEnabled(false);
        showStatus(QStringLiteral("Copying %1…").arg(next->title), false);
        progressBar_->setRange(0, 1000);
        progressBar_->setValue(0);
        progressBar_->show();
        const auto vault = vault_;
        const auto peer = shareServer_->peer();
        const auto plan = next->plan;
        QMetaObject::invokeMethod(batchWorker_,
            [worker = batchWorker_, plan, peer, vault] {
                worker->copyFromPeer(plan, peer, vault);
            },
            Qt::QueuedConnection);
        scheduleTransfersRefresh();
        return;
    }
    if (batchBusy_) {
        scheduleTransfersRefresh();
        return;
    }
    next->state = TransferJob::Running;
    next->percent = 0;
    next->currentFile.clear();
    next->speedBps = 0;
    next->startedAt = QDateTime::currentMSecsSinceEpoch();
    next->lastAt = next->startedAt;
    next->lastBytes = next->bytesDone;
    const quint64 id = next->id;
    const TransferControl control{next->stop, next->paused};
    const auto run = next->run;
    if (!run) {
        next->state = TransferJob::Failed;
        next->error = tr("This transfer cannot be restarted.");
        scheduleTransfersRefresh();
        pumpPeerCopies();
        return;
    }
    QPointer<MainWindow> self(this);
    auto progress = [self, id](const TransferProgress& progress) {
        if (!self) return;
        QMetaObject::invokeMethod(self.data(), [self, id, progress] {
            if (self) self->applyTransferProgress(id, progress);
        }, Qt::QueuedConnection);
    };
    auto* watcher = new QFutureWatcher<RemoteTransferOutcome>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, id] {
        const RemoteTransferOutcome outcome = watcher->result();
        watcher->deleteLater();
        finishCloudTransfer(id, outcome);
    });
    watcher->setFuture(QtConcurrent::run([run, control, progress] {
        return run(control, progress);
    }));
    scheduleTransfersRefresh();
}

void MainWindow::notePeerCopyFinished(const bool ok, const QString& message) {
    for (auto& job : transfers_) {
        if (job.kind != TransferJob::Kind::Peer) continue;
        if (job.state != TransferJob::Running && job.state != TransferJob::Paused) continue;
        const bool canceled = message == QStringLiteral("Canceled.");
        job.state = canceled ? TransferJob::Canceled : (ok ? TransferJob::Done : TransferJob::Failed);
        job.percent = ok && !canceled ? 100 : job.percent;
        if (ok && !canceled) {
            job.bytesDone = job.bytesTotal;
            job.filesDone = job.filesTotal;
        } else if (!canceled) {
            job.error = message;
        }
        job.plan.reset();
        break;
    }
    scheduleTransfersRefresh();
}

void MainWindow::showTransfers() {
    if (transferPanel_ == nullptr) {
        auto* panel = new QFrame(this);
        panel->setObjectName(QStringLiteral("transferPanel"));
        panel->setStyleSheet(QStringLiteral(
            "QFrame#transferPanel { background: palette(base); border: 1px solid rgba(135,135,145,54); border-radius: 10px; }"
            "QFrame#transferPanel QLabel { color: palette(text); background: transparent; }"
            "QFrame#transferPanel QPushButton { color: #ff6b6b; background: transparent; border: none; font-weight: 600; }"
            "QFrame#transferPanel QPushButton#clearDone, QFrame#transferPanel QPushButton#transferClose { color: #2672c8; }"));
        auto* layout = new QVBoxLayout(panel);
        layout->setContentsMargins(16, 14, 16, 14);
        layout->setSpacing(8);
        auto* titleRow = new QHBoxLayout();
        auto* heading = new QLabel(QStringLiteral("Transfers"), panel);
        heading->setStyleSheet(QStringLiteral("font: 600 16px \"Segoe UI\";"));
        auto* close = new QPushButton(QStringLiteral("Close"), panel);
        icons::withText(close, QStringLiteral("arke/close"));
        close->setObjectName(QStringLiteral("transferClose"));
        close->setCursor(Qt::PointingHandCursor);
        titleRow->addWidget(heading);
        titleRow->addStretch(1);
        titleRow->addWidget(close);
        layout->addLayout(titleRow);
        auto* hint = new QLabel(QStringLiteral(
            "Uploads and downloads keep going while you use the library. One runs at a time; the rest wait their turn."), panel);
        hint->setWordWrap(true);
        hint->setStyleSheet(QStringLiteral("color: #8e8e93;"));
        layout->addWidget(hint);
        transferHost_ = new QWidget(panel);
        auto* list = new QVBoxLayout(transferHost_);
        list->setContentsMargins(0, 0, 0, 0);
        list->setSpacing(8);
        layout->addWidget(transferHost_, 1);
        auto* clear = new QPushButton(QStringLiteral("Clear finished"), panel);
        icons::withText(clear, QStringLiteral("trash"));
        clear->setObjectName(QStringLiteral("clearDone"));
        clear->setCursor(Qt::PointingHandCursor);
        connect(clear, &QPushButton::clicked, this, [this] {
            transfers_.erase(std::remove_if(transfers_.begin(), transfers_.end(), [](const TransferJob& job) {
                return job.state != TransferJob::Waiting && job.state != TransferJob::Running
                    && job.state != TransferJob::Paused;
            }), transfers_.end());
            if (transfers_.empty() && transfersButton_ != nullptr) {
                transfersButton_->hide();
            }
            refreshTransfers();
        });
        connect(close, &QPushButton::clicked, panel, &QWidget::hide);
        layout->addWidget(clear, 0, Qt::AlignRight);
        transferPanel_ = panel;
    }
    refreshTransfers();
    transferPanel_->show();
    placeTransferPanel();
}

void MainWindow::placeTransferPanel() {
    if (transferPanel_ == nullptr || !transferPanel_->isVisible()) {
        return;
    }
    const int panelWidth = std::min(400, std::max(280, width() - 40));
    const int panelHeight = std::min(560, std::max(220, height() - 96));
    transferPanel_->setGeometry(width() - panelWidth - 16, 56, panelWidth, panelHeight);
    transferPanel_->raise();
}

void MainWindow::resizeEvent(QResizeEvent* event) {
    QMainWindow::resizeEvent(event);
    placeTransferPanel();
    if (approvalVeil_ != nullptr) {
        approvalVeil_->setGeometry(rect());
        approvalVeil_->raise();
    }
    syncPluginRowButtons();
}

void MainWindow::beginNewRecordFromTemplate() {
    if (!vault_ || !vault_->is_unlocked()) {
        return;
    }
    // The built-ins are resources and cost nothing. The user's templates are ordinary
    // items whose head carries the template flag, so the scan reads 64 bytes per item and
    // decrypts in full only the few that are templates.
    const auto vault = vault_;
    auto* watcher = new QFutureWatcher<std::shared_ptr<QVector<QPair<QString, RecordEntry>>>>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        const auto found = watcher->result();
        watcher->deleteLater();
        showTemplateChooser(*found);
    });
    watcher->setFuture(QtConcurrent::run([vault] {
        auto choices = std::make_shared<QVector<QPair<QString, RecordEntry>>>();
        for (const auto& document : builtinTemplates()) {
            for (const auto& entry : document.entries) {
                choices->push_back({document.templateName.isEmpty() ? entry.title
                                                                    : document.templateName,
                    entry});
            }
        }
        const auto listed = vault->list_videos();
        if (!listed) {
            return choices;
        }
        for (const auto& item : listed.value()) {
            const auto head = vault->read_video_range(item.id, 0, 64);
            if (!head || head.value().empty()) {
                continue;
            }
            const QByteArray peek(reinterpret_cast<const char*>(head.value().data()),
                static_cast<int>(head.value().size()));
            if (!looksLikeTemplate(peek)) {
                continue;
            }
            const auto full = vault->read_video_bytes(item.id);
            if (!full) {
                continue;
            }
            RecordDocument document;
            const QByteArray bytes(reinterpret_cast<const char*>(full.value().data()),
                static_cast<int>(full.value().size()));
            if (!parseRecord(bytes, &document) || !document.isTemplate) {
                continue;
            }
            for (const auto& entry : document.entries) {
                choices->push_back({document.templateName.isEmpty() ? entry.title
                                                                    : document.templateName,
                    entry});
            }
        }
        return choices;
    }));
}

void MainWindow::showTemplateChooser(const QVector<QPair<QString, RecordEntry>>& choices) {
    if (choices.isEmpty()) {
        showStatus(QStringLiteral("No templates yet. Save a record as a template to get one."), true);
        return;
    }
    CommandPopup menu(this);
    for (int index = 0; index < choices.size(); ++index) {
        icons::apply(menu.addCommand(choices.at(index).first, index + 1), QStringLiteral("arke/copy"));
    }
    const QPoint origin = importButton_->mapToGlobal(QPoint(0, importButton_->height()));
    placePopup(&menu, origin);
    const int picked = menu.exec();
    if (picked < 1 || picked > choices.size()) {
        return;
    }

    // The name the user gives here is the record's title, not the template's.
    const RecordEntry& templateEntry = choices.at(picked - 1).second;
    InWindowSheet sheet(this);
    sheet.setTitle(QStringLiteral("New from template"));
    sheet.setMessage(QStringLiteral("Name this record. The fields and their values are "
                                    "ready to edit."));
    auto* entry = sheet.addTextEntry(QLineEdit::Normal, templateEntry.title,
        QStringLiteral("Title"));
    sheet.addButton(QStringLiteral("Cancel"), 0, false, QStringLiteral("x"));
    sheet.addButton(QStringLiteral("Create"), 1, true, QStringLiteral("plus"));
    if (sheet.run() != 1) {
        return;
    }
    const QString title = entry->text().trimmed();
    if (title.isEmpty()) {
        showStatus(QStringLiteral("A record needs a title."), true);
        return;
    }
    createRecordItem(title, serializeRecord(cloneTemplate(templateEntry, title)));
}

void MainWindow::beginNewNote() {
    if (!vault_ || !vault_->is_unlocked() || batchBusy_ || contentStack_ == nullptr) {
        return;
    }
    if (textPage_ != nullptr && contentStack_->currentWidget() == textPage_) {
        if (!closeText()) {
            return;
        }
    }
    const auto targetVault = vault_;
    const auto targetShare = activeNetworkId_;
    const auto targetPath = activeNetworkPath_;
    const bool remote = networkMode_;
    InWindowSheet prompt(this);
    prompt.setTitle(QStringLiteral("New note"));
    prompt.setMessage(QStringLiteral("Name"));
    prompt.addTextEntry(QLineEdit::Normal, QStringLiteral("Note.txt"), QStringLiteral("Name"));
    prompt.addButton(QStringLiteral("Cancel"), 0, false, QStringLiteral("x"));
    prompt.addButton(QStringLiteral("Create"), 1, true, QStringLiteral("plus"));
    if (prompt.run() != 1 || vault_ != targetVault || !vault_->is_unlocked()
        || remote != networkMode_ || targetShare != activeNetworkId_ || targetPath != activeNetworkPath_) {
        return;
    }
    const QString entered = prompt.text();
    const QString name = noteFileName(entered);
    closePdf();
    if (playerWindow_ != nullptr) {
        auto* dying = playerWindow_;
        playerWindow_ = nullptr;
        contentStack_->removeWidget(dying);
        dying->close();
    }
    auto* page = static_cast<TextPage*>(textPage_);
    if (page == nullptr) {
        page = new TextPage(contentStack_);
        connect(page->backButton(), &QPushButton::clicked, this, [this] { closeText(); });
        connect(page->saveButton(), &QPushButton::clicked, this, [this] { saveOpenText(false); });
        textPage_ = page;
    }
    galleryCache_->textDocument = networkMode_ ? cloudDestination(name) : nullptr;
    openTextId_ = 0;
    openTextFolderId_ = currentFolderId_;
    openTextTitle_ = name;
    openTextTruncated_ = false;
    openTextBusy_ = false;
    closeTextAfterSave_ = false;
    page->showDocument(name, QString(), true);
    if (contentStack_->indexOf(page) < 0) {
        contentStack_->addWidget(page);
    }
    fadeStack(contentStack_, page);
    page->setFocus();
}

void MainWindow::beginText(const std::int64_t video_id, const QString& title, std::shared_ptr<CloudDocument> cloud) {
    if (!vault_ || !vault_->is_unlocked() || contentStack_ == nullptr
        || (!cloud && video_id <= 0)) {
        return;
    }
    auto* page = static_cast<TextPage*>(textPage_);
    if (page != nullptr && contentStack_->currentWidget() == page && openTextId_ == video_id && galleryCache_->textDocument == cloud) {
        return;
    }
    if (page != nullptr && contentStack_->currentWidget() == page) {
        if (!closeText()) {
            return;
        }
    }
    closePdf();
    if (playerWindow_ != nullptr) {
        auto* dying = playerWindow_;
        playerWindow_ = nullptr;
        contentStack_->removeWidget(dying);
        dying->close();
    }
    if (page == nullptr) {
        page = new TextPage(contentStack_);
        connect(page->backButton(), &QPushButton::clicked, this, [this] { closeText(); });
        connect(page->saveButton(), &QPushButton::clicked, this, [this] { saveOpenText(false); });
        textPage_ = page;
    }
    galleryCache_->textDocument = cloud;
    const auto folderId = currentFolderId_;
    openTextId_ = video_id;
    openTextFolderId_ = folderId;
    openTextTitle_ = title;
    openTextTruncated_ = false;
    openTextBusy_ = true;
    closeTextAfterSave_ = false;
    page->showDocument(title, QString(), false);
    if (contentStack_->indexOf(page) < 0) {
        contentStack_->addWidget(page);
    }
    fadeStack(contentStack_, page);
    const auto vault = cloud ? cloud->vault : vault_;
    const int generation = page->bump();
    auto* watcher = new QFutureWatcher<LoadedText>(page);
    connect(watcher, &QFutureWatcherBase::finished, page, [this, page, watcher, title, generation, video_id, folderId] {
        const LoadedText loaded = watcher->result();
        watcher->deleteLater();
        if (page->generation() != generation) {
            return;
        }
        openTextId_ = video_id;
        openTextFolderId_ = folderId;
        openTextTitle_ = title;
        openTextTruncated_ = loaded.truncated || !loaded.error.isEmpty();
        openTextBusy_ = false;
        QString body = loaded.body;
        if (!loaded.error.isEmpty()) {
            body = loaded.error;
            showNotice(loaded.error);
        } else if (loaded.truncated) {
            body += QStringLiteral("\n\n— This file is longer than the editor can change. —");
        }
        page->showDocument(title, body, loaded.error.isEmpty() && !loaded.truncated);
    });
    watcher->setFuture(QtConcurrent::run([vault, video_id, cloud] {
        constexpr std::uint64_t cap = 2U * 1024U * 1024U;
        LoadedText loaded;
        if (cloud && (!vault || video_id <= 0)) {
            const std::atomic_bool neverCanceled{false};
            auto text = cloud->loadText(neverCanceled, cap);
            loaded.body = text.body;
            loaded.truncated = text.truncated;
            loaded.error = text.error;
            return loaded;
        }
        if (!vault || video_id <= 0) {
            loaded.error = QStringLiteral("This note has no readable storage.");
            return loaded;
        }
        QByteArray data;
        std::uint64_t offset = 0U;
        bool read_failed = false;
        while (static_cast<std::uint64_t>(data.size()) < cap) {
            const auto room = cap - static_cast<std::uint64_t>(data.size());
            const auto want = std::min<std::uint64_t>(256U * 1024U, room);
            auto chunk = vault->read_video_range(video_id, offset, static_cast<std::size_t>(want));
            if (!chunk) {
                read_failed = true;
                break;
            }
            if (chunk.value().empty()) {
                break;
            }
            const auto& bytes = chunk.value();
            const auto take = std::min<std::size_t>(bytes.size(), static_cast<std::size_t>(room));
            data.append(reinterpret_cast<const char*>(bytes.data()), static_cast<int>(take));
            offset += take;
            if (take < bytes.size()) {
                break;
            }
        }
        // Neither stopping at the cap nor a short read proves the end of the
        // file: a file of exactly the cap leaves nothing more to read, while a
        // longer one can only be recognised by looking. One byte past what was
        // read decides it, because treating a partial read as complete would let
        // Save write back a shortened copy. A read that failed leaves the length
        // unknown, which is equally unsafe to edit.
        if (read_failed) {
            loaded.truncated = true;
        } else {
            auto probe = vault->read_video_range(video_id, offset, 1U);
            if (!probe || !probe.value().empty()) {
                loaded.truncated = true;
            }
        }
        loaded.body = QString::fromUtf8(data);
        if (loaded.body.startsWith(QChar(0xFEFF))) {
            loaded.body.remove(0, 1);
        }
        return loaded;
    }));
}

bool MainWindow::closeText(const bool force) {
    if (textPage_ == nullptr || contentStack_ == nullptr) {
        return true;
    }
    if (contentStack_->currentWidget() != textPage_) {
        return true;
    }
    auto* page = static_cast<TextPage*>(textPage_);
    if (!force && openTextBusy_ && page != nullptr && page->dirty()) {
        return false;
    }
    if (!force && page != nullptr && !openTextTruncated_ && page->dirty()) {
        InWindowSheet prompt(this);
        prompt.setTitle(QStringLiteral("Save note"));
        prompt.setMessage(QStringLiteral("Save changes to %1?").arg(openTextTitle_));
        prompt.addButton(QStringLiteral("Cancel"), 0, false, QStringLiteral("x"));
        prompt.addButton(QStringLiteral("Discard"), 2, false, QStringLiteral("undo-2"));
        prompt.addButton(QStringLiteral("Save"), 1, true, QStringLiteral("check"));
        const int answer = prompt.run();
        if (answer == 0) {
            return false;
        }
        if (answer == 1) {
            saveOpenText(true);
            return false;
        }
    }
    if (page != nullptr) {
        page->bump();
    }
    galleryCache_->textDocument.reset();
    openTextId_ = 0;
    openTextTitle_.clear();
    openTextTruncated_ = false;
    openTextBusy_ = false;
    closeTextAfterSave_ = false;
    if (pages_ != nullptr) {
        fadeStack(contentStack_, pages_);
    }
    return true;
}

void MainWindow::saveOpenText(const bool closeAfter) {
    auto* page = static_cast<TextPage*>(textPage_);
    if (page == nullptr || !vault_ || !vault_->is_unlocked() || openTextTruncated_ || openTextBusy_) {
        return;
    }
    const QString body = page->documentText();
    const QByteArray utf8 = body.toUtf8();
    const QString title = openTextTitle_.isEmpty() ? QStringLiteral("Note.txt") : openTextTitle_;
    const std::int64_t previous = openTextId_;
    const std::int64_t folderId = openTextFolderId_;
    // A note that is already in the vault keeps the name it has; only a new one
    // is sanitized into a safe name.
    const QString safeTitle = previous > 0 ? title : noteFileName(title);
    const int generation = page->generation();
    closeTextAfterSave_ = closeAfter;
    openTextBusy_ = true;
    page->setBusy(true);
    const auto vault = vault_;
    const auto cloud = galleryCache_->textDocument;
    auto* watcher = new QFutureWatcher<TextSaveOutcome>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, page, generation, previous, folderId, title, cloud] {
        const TextSaveOutcome outcome = watcher->result();
        watcher->deleteLater();
        const bool current = page->generation() == generation;
        if (current) {
            openTextBusy_ = false;
            page->setBusy(false);
        }
        if (!outcome.ok) {
            closeTextAfterSave_ = false;
            lockAfterTextSave_ = false;
            if (current) {
                if (cloud) showNotice(outcome.error);
                setError(galleryStatus_, outcome.error.isEmpty()
                    ? QStringLiteral("The note could not be saved.")
                    : outcome.error);
                galleryStatus_->setVisible(true);
            }
            resetAutoLock();
            return;
        }
        const bool collapsed = outcome.already && outcome.id != previous;
        if (current) {
            page->markSaved();
            if (collapsed) {
                openTextId_ = 0;
            } else {
                openTextId_ = outcome.id;
                openTextFolderId_ = folderId;
                openTextTitle_ = title;
            }
        }
        if (cloud) {
            if (!current) return;
            refreshGallery();
        } else if (previous > 0 && outcome.id == previous) {
            // Edited in place: the row is already listed, but the size it shows
            // and the library total are now stale.
            refreshGallery();
        } else if (!collapsed && findListItemById(iconList_, outcome.id) == nullptr) {
            revealVideo(
                outcome.id,
                title,
                outcome.size,
                folderId,
                QDateTime::currentSecsSinceEpoch());
        } else {
            recountLibrary();
        }
        showStatus(collapsed
            ? QStringLiteral("That text is already in the library.")
            : QStringLiteral("Saved"), false);
        if (closeTextAfterSave_) {
            closeTextAfterSave_ = false;
            closeText(true);
        }
        if (lockAfterTextSave_) {
            lockAfterTextSave_ = false;
            lockVault();
        }
    });
    watcher->setFuture(QtConcurrent::run([vault, safeTitle, utf8, previous, folderId, cloud] {
        TextSaveOutcome outcome;
        if (cloud) {
            outcome.error = cloud->save(utf8);
            outcome.ok = outcome.error.isEmpty();
            outcome.id = previous;
            outcome.size = utf8.size();
            return outcome;
        }
        try {
            // The content goes to the core in memory. A note is never written to
            // disk in the clear, not even for a moment in the system temp folder.
            const std::span<const unsigned char> content(
                reinterpret_cast<const unsigned char*>(utf8.constData()),
                static_cast<std::size_t>(utf8.size()));
            const std::string name = safeTitle.toStdString();
            if (previous > 0) {
                // Editing the note that is open: rewrite it in place, so the
                // item keeps its id, folder, tags and place in the library
                // instead of being replaced by a copy of itself.
                const auto replaced = vault->replace_video_content(previous, content, name);
                if (!replaced) {
                    outcome.error = vaultErrorText(replaced.error());
                    return outcome;
                }
                outcome.ok = true;
                outcome.id = previous;
                outcome.size = utf8.size();
                return outcome;
            }
            bool already = false;
            auto imported = vault->import_bytes(content, name, folderId, &already);
            if (!imported) {
                outcome.error = vaultErrorText(imported.error());
                return outcome;
            }
            outcome.ok = true;
            outcome.already = already;
            outcome.id = imported.value();
            outcome.size = utf8.size();
        } catch (const std::exception&) {
            outcome = {};
            outcome.error = QStringLiteral("The note could not be saved.");
        }
        return outcome;
    }));
}

void MainWindow::refreshTransfers() {
    if (transferHost_ == nullptr) return;
    auto* layout = qobject_cast<QVBoxLayout*>(transferHost_->layout());
    if (layout == nullptr) return;
    while (QLayoutItem* child = layout->takeAt(0)) {
        if (child->widget() != nullptr) child->widget()->deleteLater();
        delete child;
    }
    if (transfers_.empty()) {
        auto* empty = new QLabel(QStringLiteral("No transfers yet. Uploads and downloads will appear here."), transferHost_);
        empty->setWordWrap(true);
        empty->setAlignment(Qt::AlignCenter);
        empty->setStyleSheet(QStringLiteral("color: #aeaeb2; padding: 18px;"));
        layout->addWidget(empty);
        layout->addStretch(1);
        return;
    }
    const auto sizeText = [](const qint64 bytes) {
        return QLocale().formattedDataSize(std::max<qint64>(0, bytes), 1, QLocale::DataSizeSIFormat);
    };
    for (int index = static_cast<int>(transfers_.size()) - 1; index >= 0; --index) {
        const TransferJob job = transfers_[static_cast<std::size_t>(index)];
        auto* row = new QWidget(transferHost_);
        row->setObjectName(QStringLiteral("transferEntry"));
        row->setAttribute(Qt::WA_StyledBackground);
        row->setStyleSheet(QStringLiteral("QWidget#transferEntry { background: palette(button); border-radius: 8px;"
            " border: 1px solid rgba(135,135,145,40); }"));
        auto* box = new QVBoxLayout(row);
        box->setContentsMargins(11, 9, 11, 9);
        box->setSpacing(5);

        auto* line = new QHBoxLayout();
        line->setSpacing(6);
        auto* direction = new QLabel(job.direction, row);
        direction->setStyleSheet(QStringLiteral(
            "background: palette(highlight); color: palette(highlighted-text); border-radius: 5px;"
            " padding: 1px 6px; font-size: 11px; font-weight: 600;"));
        line->addWidget(direction, 0, Qt::AlignTop);
        auto* title = new QLabel(job.title, row);
        title->setTextFormat(Qt::PlainText);
        title->setWordWrap(true);
        title->setStyleSheet(QStringLiteral("font-weight: 600;"));
        line->addWidget(title, 1);
        const QString stateWord = job.state == TransferJob::Waiting ? tr("Waiting")
            : job.state == TransferJob::Running ? tr("Transferring")
            : job.state == TransferJob::Paused ? tr("Paused")
            : job.state == TransferJob::Done ? tr("Done")
            : job.state == TransferJob::Failed ? tr("Failed") : tr("Canceled");
        auto* state = new QLabel(stateWord, row);
        state->setStyleSheet(QStringLiteral("color: #8e8e93; font-size: 11px;"));
        line->addWidget(state, 0, Qt::AlignTop);
        box->addLayout(line);

        if (!job.source.isEmpty() || !job.destination.isEmpty()) {
            auto* route = new QLabel(QStringLiteral("%1  →  %2").arg(job.source, job.destination), row);
            route->setTextFormat(Qt::PlainText);
            route->setWordWrap(true);
            route->setStyleSheet(QStringLiteral("color: #8e8e93; font-size: 11px;"));
            box->addWidget(route);
        }
        const bool alive = job.state == TransferJob::Waiting || job.state == TransferJob::Running
            || job.state == TransferJob::Paused;
        if (!job.currentFile.isEmpty() && (job.state == TransferJob::Running || job.state == TransferJob::Paused)) {
            auto* current = new QLabel(tr("Current: %1").arg(job.currentFile), row);
            current->setTextFormat(Qt::PlainText);
            current->setWordWrap(true);
            current->setStyleSheet(QStringLiteral("color: #8e8e93; font-size: 11px;"));
            box->addWidget(current);
        }
        const bool showProgress = job.state == TransferJob::Running || job.state == TransferJob::Paused
            || job.state == TransferJob::Done || job.state == TransferJob::Failed
            || (job.state == TransferJob::Canceled && (job.bytesDone > 0 || job.filesDone > 0));
        if (showProgress) {
            auto* bar = new QProgressBar(row);
            bar->setRange(0, 100);
            bar->setValue(std::clamp(job.percent, 0, 100));
            bar->setTextVisible(false);
            bar->setFixedHeight(7);
            box->addWidget(bar);
            QStringList parts;
            if (job.filesTotal > 0)
                parts << tr("%1 of %2 files").arg(job.filesDone).arg(job.filesTotal);
            if (job.bytesTotal > 0)
                parts << tr("%1 of %2").arg(sizeText(job.bytesDone), sizeText(job.bytesTotal));
            else if (job.bytesDone > 0)
                parts << sizeText(job.bytesDone);
            parts << QStringLiteral("%1%").arg(std::clamp(job.percent, 0, 100));
            if ((job.state == TransferJob::Running || job.state == TransferJob::Paused)
                && job.speedBps > 0) {
                parts << tr("%1/s").arg(sizeText(job.speedBps));
                if (job.bytesTotal > job.bytesDone && job.state == TransferJob::Running) {
                    const qint64 remaining = (job.bytesTotal - job.bytesDone) * 1000 / job.speedBps;
                    parts << tr("%1 left").arg(remaining >= 3600
                        ? QStringLiteral("%1:%2:%3").arg(remaining / 3600000)
                            .arg((remaining / 60000) % 60, 2, 10, QLatin1Char('0'))
                            .arg((remaining / 1000) % 60, 2, 10, QLatin1Char('0'))
                        : QStringLiteral("%1:%2").arg(remaining / 60000)
                            .arg((remaining / 1000) % 60, 2, 10, QLatin1Char('0')));
                }
            }
            auto* stats = new QLabel(parts.join(QStringLiteral(" · ")), row);
            stats->setTextFormat(Qt::PlainText);
            stats->setWordWrap(true);
            stats->setStyleSheet(QStringLiteral("color: #8e8e93; font-size: 11px;"));
            box->addWidget(stats);
        }
        if (!job.error.isEmpty() && job.state == TransferJob::Failed) {
            auto* error = new QLabel(job.error, row);
            error->setTextFormat(Qt::PlainText);
            error->setWordWrap(true);
            error->setStyleSheet(QStringLiteral("color: #ff6b6b; font-size: 11px;"));
            box->addWidget(error);
        }
        auto* actions = new QHBoxLayout();
        actions->addStretch(1);
        const quint64 id = job.id;
        if (job.kind == TransferJob::Kind::Cloud
            && (job.state == TransferJob::Running || job.state == TransferJob::Paused)) {
            auto* pause = new QPushButton(job.state == TransferJob::Paused ? tr("Resume") : tr("Pause"), row);
            connect(pause, &QPushButton::clicked, this, [this, id] {
                for (auto& item : transfers_) {
                    if (item.id != id) continue;
                    if (!item.paused) break;
                    const bool pauseNow = !item.paused->load();
                    item.paused->store(pauseNow);
                    item.state = pauseNow ? TransferJob::Paused : TransferJob::Running;
                    break;
                }
                scheduleTransfersRefresh();
            });
            actions->addWidget(pause);
        }
        if ((job.kind == TransferJob::Kind::Cloud || job.kind == TransferJob::Kind::Peer)
            && (job.state == TransferJob::Failed || job.state == TransferJob::Canceled)
            && job.kind == TransferJob::Kind::Cloud && job.run) {
            auto* retry = new QPushButton(tr("Retry"), row);
            connect(retry, &QPushButton::clicked, this, [this, id] {
                for (auto& item : transfers_) {
                    if (item.id != id) continue;
                    item.stop = std::make_shared<std::atomic_bool>(false);
                    item.paused = std::make_shared<std::atomic_bool>(false);
                    item.state = TransferJob::Waiting;
                    item.percent = 0;
                    item.filesDone = 0;
                    item.bytesDone = 0;
                    item.currentFile.clear();
                    item.error.clear();
                    item.speedBps = 0;
                    item.startedAt = 0;
                    item.lastAt = 0;
                    break;
                }
                scheduleTransfersRefresh();
                pumpPeerCopies();
            });
            actions->addWidget(retry);
        }
        if (alive) {
            auto* cancel = new QPushButton(tr("Cancel"), row);
            icons::withText(cancel, QStringLiteral("x"));
            connect(cancel, &QPushButton::clicked, this, [this, id] {
                for (auto& item : transfers_) {
                    if (item.id != id) continue;
                    if (item.stop) item.stop->store(true);
                    if (item.paused) item.paused->store(false);
                    if (item.state == TransferJob::Waiting) {
                        item.state = TransferJob::Canceled;
                        item.plan.reset();
                    }
                    break;
                }
                scheduleTransfersRefresh();
                pumpPeerCopies();
            });
            actions->addWidget(cancel);
        }
        box->addLayout(actions);
        layout->addWidget(row);
    }
    layout->addStretch(1);
}

void MainWindow::openShare() {
    if (!vault_ || !vault_->is_unlocked()) {
        return;
    }
    ensureShareServer();
    shareServer_->setLocalVault(vault_);
    if (!shareServer_->running()) {
        QString error;
        if (!shareServer_->start(vault_->root_path(), &error)) {
            InWindowSheet notice(this);
            notice.setTitle(QStringLiteral("Share with phone"));
            notice.setMessage(error, true);
            notice.addButton(QStringLiteral("OK"), 1, true, QStringLiteral("check"));
            notice.run();
            return;
        }
    }
    shareServer_->showDialog(this);
}

void MainWindow::lockVault() {
    autoLockTimer_->stop();
    if (!closeText()) {
        if (closeTextAfterSave_) {
            lockAfterTextSave_ = true;
        } else {
            resetAutoLock();
        }
        return;
    }

    // The ordinary Lock action is a HARD lock: sharing stops, the SQLCipher
    // connection closes, the master key is wiped and every reader that outlived
    // the vault mutex is revoked. Only when this PC is actually sharing does
    // the user get a choice, and then the alternative is labelled as what it
    // is — a screen-only lock that keeps the keys alive.
    const bool interactive = interactiveLock_;
    interactiveLock_ = true;
    bool keepSharing = privacyScreenActive_ && interactive;
    if (peerLinked() && interactive) {
        InWindowSheet sheet(this);
        sheet.setTitle(QStringLiteral("Lock this PC"));
        sheet.setMessage(QStringLiteral(
            "A phone is still connected.\n\n"
            "Locking wipes the vault keys from memory and stops sharing. "
            "Hiding the screen keeps the vault UNLOCKED in this program so the "
            "phone can keep reading and copying it."));
        sheet.addButton(QStringLiteral("Lock and stop sharing"), 1, true, QStringLiteral("lock"));
        sheet.addButton(QStringLiteral("Hide screen, keep sharing"), 2, false, QStringLiteral("wifi"));
        sheet.addButton(QStringLiteral("Cancel"), 0, false, QStringLiteral("x"));
        const int choice = sheet.run();
        if (choice == 0) {
            resetAutoLock(); // Nothing happened: the vault stays as it was.
            return;
        }
        keepSharing = choice == 2;
    }

    if (settingsPage_) {
        auto* page = settingsPage_;
        settingsPage_ = nullptr;
        contentStack_->setCurrentWidget(pages_);
        contentStack_->removeWidget(page);
        delete page;
    }
    closeSync(); // A hidden-but-shared vault must not keep desktop sync running.
    if (networkImportStop_) networkImportStop_->store(true);
    for (auto& job : transfers_) {
        if (job.kind != TransferJob::Kind::Cloud) continue;
        if (job.stop) job.stop->store(true);
        if (job.paused) job.paused->store(false);
    }
    if (galleryCache_->previewStop) galleryCache_->previewStop->store(true);
    galleryCache_->previewDocument.reset();
    galleryCache_->textDocument.reset();
    leaveNetworkMode();
    clearCloudSessions();
    for (auto& job : transfers_) {
        if (job.kind != TransferJob::Kind::Cloud) continue;
        job.run = {};
        job.onDone = {};
        if (job.state == TransferJob::Waiting) job.state = TransferJob::Canceled;
    }
    clearNetworkSessionPasswords();
    activeNetworkId_.clear();
    activeNetworkPassword_.clear();
    networkRememberSaved_ = false;
    if (pluginMusic_) { pluginMusic_->setVault({}); contentStack_->setCurrentWidget(pages_); }
    if (soundCloud_) { soundCloud_->setVault({}); contentStack_->setCurrentWidget(pages_); }
    if (musicLibrary_) {
        musicLibrary_->setPlayer(nullptr);
        musicLibrary_->setVault({});
        contentStack_->setCurrentWidget(pages_);
    }
    if (extensionTools_) { extensionTools_->stopAndClear(); contentStack_->setCurrentWidget(pages_); }
    syncKeys_.wipe(); // The derived sync keys die with the unlock.
    finishPeerApproval(false);
    dismissPeerBrowser();
    std::filesystem::path root;
    if (transferPanel_ != nullptr) {
        transferPanel_->hide();
    }
    if (playerWindow_ != nullptr) {
        auto* dying = playerWindow_;
        playerWindow_ = nullptr;
        dying->close();
    }
    if (musicWindow_ != nullptr) {
        // The bar is a process-wide singleton now: a hard lock stops it and
        // clears its queue, but the widget itself survives for the next unlock.
        musicWindow_ = nullptr;
        if (auto* bar = MusicWindow::instance(); bar != nullptr) {
            bar->close();
        }
    }
    // A record window shows decrypted values, so it must not outlive the vault.
    if (recordWindow_ != nullptr) {
        auto* dying = recordWindow_;
        recordWindow_ = nullptr;
        dying->close();
    }

    // File ids start over in every vault. Thumbnails, durations, and file
    // types kept from the one being locked would be drawn on the next one.
    if (galleryCache_ != nullptr) {
        galleryCache_->thumbs.clear();
        galleryCache_->thumbOrder.clear();
        galleryCache_->iconRows.clear();
        galleryCache_->treeRows.clear();
        galleryCache_->media.clear();
        galleryCache_->kinds.clear();
        galleryCache_->pdfThumbs.clear();
    }
    pendingVideos_.clear();
    galleryQueue_.clear();
    galleryQueueIndex_ = 0;
    decoratedIds_.clear();
    galleryListing_ = false;
    metadataRequested_.clear();
    galleryCache_->copiedLocal.clear();
    galleryCache_->copiedRemote.clear();
    galleryCache_->copySource = {};
    galleryCache_->space.clear();
    cutItems_.clear();
    dragPayload_.clear();
    dragPayloadValid_ = false;
    pendingSelection_.clear();
    ++galleryGeneration_;
    if (folderPane_ != nullptr) {
        folderPane_->hide();
    }
    if (vault_) {
        root = vault_->root_path();
    }
    importButton_->setEnabled(true);
    importFolderButton_->setEnabled(true);
    settingsButton_->setEnabled(true);
    detailsTree_->clear();
    iconList_->clear();
    tagFilterNames_.clear();
    {
        const QSignalBlocker blocker(tagFilterButton_);
        tagFilterButton_->setTags({});
    }
    searchText_.clear();
    currentFolderId_ = 0;
    folders_.clear();
    if (explorer_) explorer_->clear();
    if (galleryPreview_) galleryPreview_->clear();
    if (folderTree_) folderTree_->clear();
    searchEdit_->clear();
    searchTimer_->stop();
    rebuildBreadcrumb();

    if (keepSharing && vault_ && vault_->is_unlocked()) {
        enterPrivacyScreen(root);
        return;
    }

    // Hard lock. Stopping the share server first is what actually revokes the
    // phone's access: its per-connection vault handle is dropped and the
    // session token and link key are wiped before the keys go away.
    privacyScreenActive_ = false;
    if (shareServer_) {
        shareServer_->setLocalVault(nullptr);
        shareServer_->stop();
    }
    if (vault_) {
        vault_->lock();
        vault_.reset();
    }
    showLogin(root);
}

void MainWindow::enterPrivacyScreen(const std::filesystem::path& root) {
    // Deliberately does NOT touch the vault: sharing keeps working because the
    // vault stays unlocked. The banner on the login page says so.
    privacyScreenActive_ = true;
    showLogin(root);
}

void MainWindow::resetAutoLock() {
    if (autoLockTimer_ == nullptr) {
        return;
    }
    const int interval = autoLockMilliseconds();
    if (!vault_ || !vault_->is_unlocked() || interval <= 0) {
        autoLockTimer_->stop();
        return;
    }
    autoLockTimer_->setInterval(interval);
    autoLockTimer_->start();
}

void MainWindow::setError(QLabel* label, const QString& message) {
    label->setText(message);
    label->setVisible(!message.isEmpty());
    if (label == galleryStatus_) {
        label->setProperty("problem", !message.isEmpty());
        label->style()->unpolish(label);
        label->style()->polish(label);
    }
}

void MainWindow::showNotice(const QString& message) {
    if (notice_ == nullptr) {
        notice_ = new QLabel(this);
        notice_->setAlignment(Qt::AlignCenter);
        notice_->setTextFormat(Qt::PlainText);
        notice_->setWordWrap(true);
        notice_->setStyleSheet(QStringLiteral(
            "QLabel { background-color: #c62828; color: white; border-radius: 8px;"
            " padding: 8px 14px; font: 600 12px \"Segoe UI\"; }"));
        notice_->setAttribute(Qt::WA_TransparentForMouseEvents);
        notice_->hide();
    }
    if (noticeTimer_ == nullptr) {
        noticeTimer_ = new QTimer(this);
        noticeTimer_->setSingleShot(true);
        connect(noticeTimer_, &QTimer::timeout, this, [this] {
            auto* effect = qobject_cast<QGraphicsOpacityEffect*>(notice_->graphicsEffect());
            if (effect == nullptr) {
                notice_->hide();
                return;
            }
            const int generation = notice_->property("noticeGen").toInt();
            auto* fade = new QPropertyAnimation(effect, "opacity", notice_);
            fade->setDuration(180);
            fade->setStartValue(effect->opacity());
            fade->setEndValue(0.0);
            fade->setEasingCurve(QEasingCurve::InCubic);
            connect(fade, &QPropertyAnimation::finished, notice_, [this, generation] {
                if (notice_->property("noticeGen").toInt() == generation) {
                    notice_->hide();
                }
            });
            fade->start(QAbstractAnimation::DeleteWhenStopped);
        });
    }
    notice_->setMaximumWidth(std::max(160, std::min(width() - 48, 560)));
    notice_->setText(message);
    notice_->adjustSize();
    const int boxWidth = std::min(notice_->sizeHint().width(), std::max(160, this->width() - 48));
    const int boxHeight = std::max({notice_->sizeHint().height(), notice_->heightForWidth(boxWidth), 32});
    const QPoint end((this->width() - boxWidth) / 2, this->height() - boxHeight - 84);
    notice_->setGeometry(QRect(end + QPoint(0, 16), QSize(boxWidth, boxHeight)));
    notice_->raise();
    notice_->show();
    auto* effect = new QGraphicsOpacityEffect(notice_);
    effect->setOpacity(0.0);
    notice_->setGraphicsEffect(effect);
    const int generation = notice_->property("noticeGen").toInt() + 1;
    notice_->setProperty("noticeGen", generation);
    auto* fade = new QPropertyAnimation(effect, "opacity", notice_);
    fade->setDuration(180);
    fade->setStartValue(0.0);
    fade->setEndValue(1.0);
    fade->setEasingCurve(QEasingCurve::OutCubic);
    fade->start(QAbstractAnimation::DeleteWhenStopped);
    auto* slide = new QPropertyAnimation(notice_, "pos", notice_);
    slide->setDuration(220);
    slide->setStartValue(end + QPoint(0, 16));
    slide->setEndValue(end);
    slide->setEasingCurve(QEasingCurve::OutCubic);
    slide->start(QAbstractAnimation::DeleteWhenStopped);
    noticeTimer_->start(2600);
}

void MainWindow::showStatus(const QString& message, const bool problem) {
    if (galleryStatus_ == nullptr) {
        return;
    }
    galleryStatus_->setText(message);
    galleryStatus_->setVisible(!message.isEmpty());
    galleryStatus_->setProperty("problem", problem);
    galleryStatus_->style()->unpolish(galleryStatus_);
    galleryStatus_->style()->polish(galleryStatus_);
}

} // namespace videovault::app
