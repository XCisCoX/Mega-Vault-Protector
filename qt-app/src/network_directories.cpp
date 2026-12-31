#include "videovault/app/network_directories.hpp"

#include "videovault/app/byte_source.hpp"
#include "videovault/app/icons.hpp"
#include "videovault/app/media_decoder.hpp"
#include "videovault/app/pdf_window.hpp"
#include "videovault/app/proxy_settings.hpp"
#include "videovault/app/remote_stream_source.hpp"


#include "videovault/core/vault.hpp"
#include <QPainter>
#include <QSet>
#include <QStyledItemDelegate>
#include <QTemporaryFile>
#include <cstring>
#include <QAction>
#include <QBuffer>
#include <QTemporaryDir>
#include <QJsonArray>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <QUuid>
#include <QUuid>
#include <QtEndian>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QApplication>
#include <QShortcut>
#include <QMouseEvent>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include "videovault/app/window_file_picker.hpp"
#include <QFileInfo>
#include <QFormLayout>
#include <QCheckBox>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QHash>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenu>

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPalette>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QStyle>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>
#include <QXmlStreamReader>
#include <QtConcurrent/QtConcurrentRun>
#include <chrono>
#include <cstdio>
#include <limits>
#include <mutex>
#include <thread>

#ifndef Q_OS_WIN
#include <QEventLoop>
#include <QSslError>
#include "webdav_tls.hpp"
#endif

#include <algorithm>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>
#include <wincrypt.h>
#include <winnetwk.h>
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "mpr.lib")
#endif

namespace videovault::app {

bool TransferControl::waitIfPaused() const {
    for (;;) {
        if (canceled()) return false;
        if (!paused || !paused->load()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
    }
}

namespace {

constexpr auto kLocationsKey = "network/locations";
constexpr auto kCredentialsKey = "network/credentialStore";

QHash<QString, QString>& sessionPasswords() {
    static QHash<QString, QString> passwords;
    return passwords;
}

QStringList splitNonEmpty(const QString& text, const QChar separator) {
    QStringList parts;
    for (const QString& part : text.split(separator))
        if (!part.isEmpty()) parts.append(part);
    return parts;
}

QString normalizeWebDavAddress(const QString& raw, const QString& folderText, QString* error) {
    const QString input = raw.trimmed();
    if (input.isEmpty()) {
        if (error) *error = QStringLiteral("Enter the server URL, for example https://nas.local:8443/dav");
        return {};
    }
    QUrl url(input);
    if (!url.isValid() || url.host().isEmpty() || url.scheme().isEmpty()) {
        if (error) *error = QStringLiteral("Enter a valid WebDAV URL, for example https://nas.local:8443/dav");
        return {};
    }
    const QString scheme = url.scheme().toLower();
    const QString host = url.host().toLower();
    const bool loopback = host == QStringLiteral("127.0.0.1") || host == QStringLiteral("localhost")
        || host == QStringLiteral("::1");
    if (scheme != QStringLiteral("https") && !(scheme == QStringLiteral("http") && loopback)) {
        if (error) *error = QStringLiteral("WebDAV must use https://. Plain http:// is allowed only for loopback.");
        return {};
    }
    QString path = url.path(QUrl::FullyDecoded);
    while (path.endsWith('/')) path.chop(1);
    QString folder = folderText.trimmed();
    folder.replace('\\', '/');
    while (folder.startsWith('/')) folder.remove(0, 1);
    while (folder.endsWith('/')) folder.chop(1);
    if (!folder.isEmpty()) path += '/' + folder;
    url.setPath(path.isEmpty() ? QStringLiteral("/") : path);
    url.setQuery(QString());
    url.setFragment(QString());
    QString normalized = url.toString(QUrl::RemoveQuery | QUrl::RemoveFragment);
    while (normalized.endsWith('/') && normalized.count('/') > 2) normalized.chop(1);
    return normalized;
}

QString normalizeSmbAddress(const QString& raw, const QString& folderText, QString* error) {
    QString text = raw.trimmed();
    if (text.isEmpty()) {
        if (error) *error = QStringLiteral("Enter a shared folder, like \\\\server\\share");
        return {};
    }
    text.replace('/', '\\');
    if (!text.startsWith(QStringLiteral("\\\\"))) text.prepend(QStringLiteral("\\\\"));
    const QStringList parts = splitNonEmpty(text.mid(2), QLatin1Char('\\'));
    if (parts.size() < 2) {
        if (error) *error = QStringLiteral("Enter a shared folder, like \\\\server\\share");
        return {};
    }
    QString result = QStringLiteral("\\\\") + parts.at(0) + QLatin1Char('\\') + parts.at(1);
    QStringList tail;
    for (int i = 2; i < parts.size(); ++i) tail.append(parts.at(i));
    QString folder = folderText.trimmed();
    folder.replace('/', '\\');
    for (const QString& part : splitNonEmpty(folder, QLatin1Char('\\'))) tail.append(part);
    for (const QString& part : tail) result += QLatin1Char('\\') + part;
    return result;
}

void splitLocationAddress(const QString& protocol, const QString& address, QString* server, QString* folder) {
    server->clear();
    folder->clear();
    if (protocol == QStringLiteral("webdav")) {
        QUrl url(address);
        QString path = url.path(QUrl::FullyDecoded);
        while (path.startsWith('/')) path.remove(0, 1);
        while (path.endsWith('/')) path.chop(1);
        *folder = path;
        url.setPath(QStringLiteral("/"));
        url.setQuery(QString());
        url.setFragment(QString());
        QString base = url.toString(QUrl::RemoveQuery | QUrl::RemoveFragment);
        while (base.endsWith('/') && base.count('/') > 2) base.chop(1);
        *server = base;
        return;
    }
    QString raw = address;
    raw.replace('/', '\\');
    if (raw.startsWith(QStringLiteral("\\\\"))) raw = raw.mid(2);
    const QStringList parts = splitNonEmpty(raw, QLatin1Char('\\'));
    if (parts.size() >= 2) {
        *server = QStringLiteral("\\\\") + parts.at(0) + QLatin1Char('\\') + parts.at(1);
        QStringList tail;
        for (int i = 2; i < parts.size(); ++i) tail.append(parts.at(i));
        *folder = tail.join(QLatin1Char('\\'));
    } else {
        *server = address;
    }
}

QString defaultLocationName(const NetworkLocation& location) {
    if (!location.name.trimmed().isEmpty()) return location.name.trimmed();
    if (location.protocol == QStringLiteral("smb")) {
        QString raw = location.address;
        if (raw.startsWith(QStringLiteral("\\\\"))) raw = raw.mid(2);
        const QStringList parts = splitNonEmpty(raw, QLatin1Char('\\'));
        if (parts.size() >= 2) return parts.at(1) + QStringLiteral(" (") + parts.at(0) + QLatin1Char(')');
        return location.address;
    }
    const QUrl url(location.address);
    QString path = url.path();
    while (path.endsWith('/')) path.chop(1);
    const QString last = path.section('/', -1);
    return last.isEmpty() ? url.host() : last;
}

QString protocolLabel(const QString& protocol) {
    return protocol == QStringLiteral("smb") ? QStringLiteral("Shared folder (SMB)")
                                             : QStringLiteral("WebDAV (HTTPS)");
}

QHash<QString, QJsonObject> loadCredentialMap() {
    QHash<QString, QJsonObject> result;
    const QByteArray sealed = QSettings().value(QString::fromLatin1(kCredentialsKey)).toByteArray();
    if (sealed.isEmpty()) return result;
    bool ok = false;
    QByteArray plain = unsealNetworkCredentialStore(sealed, &ok);
    const auto document = QJsonDocument::fromJson(plain);
    plain.fill(0);
    if (!ok || !document.isObject() || document.object().value(QStringLiteral("version")).toInt() != 1) {
        return result;
    }
    const QJsonObject entries = document.object().value(QStringLiteral("entries")).toObject();
    for (auto it = entries.begin(); it != entries.end(); ++it) {
        if (it.value().isObject()) result.insert(it.key(), it.value().toObject());
    }
    return result;
}

bool saveCredentialMap(const QHash<QString, QJsonObject>& entries, QString* error) {
    if (entries.isEmpty()) {
        QSettings store;
        store.remove(QString::fromLatin1(kCredentialsKey));
        store.sync();
        return true;
    }
    QJsonObject map;
    for (auto it = entries.begin(); it != entries.end(); ++it) map.insert(it.key(), it.value());
    QByteArray plain = QJsonDocument(QJsonObject{
        {QStringLiteral("version"), 1}, {QStringLiteral("entries"), map}}).toJson(QJsonDocument::Compact);
    bool ok = false;
    const QByteArray sealed = sealNetworkCredentialStore(plain, &ok);
    plain.fill(0);
    if (!ok) {
        if (error) *error = QStringLiteral("Cannot save securely. Unlock the OS credential store "
            "(Linux requires secret-tool and Secret Service).");
        return false;
    }
    QSettings store;
    store.setValue(QString::fromLatin1(kCredentialsKey), sealed);
    store.sync();
    if (store.status() != QSettings::NoError) {
        if (error) *error = QStringLiteral("Cannot save network credentials.");
        return false;
    }
    return true;
}

QByteArray basicAuthHeader(const QString& username, const QString& password) {
    if (username.isEmpty() && password.isEmpty()) return {};
    return "Basic " + (username + QLatin1Char(':') + password).toUtf8().toBase64();
}

QUrl webDavUrl(const QString& base, const QString& relative, const bool directory) {
    const QUrl baseUrl(base);
    QString scheme = baseUrl.scheme();
    QString host = baseUrl.host();
    if (host.contains(':')) host = QLatin1Char('[') + host + QLatin1Char(']');
    const int port = baseUrl.port();
    const QString portPart = port >= 0 ? QStringLiteral(":%1").arg(port) : QString();
    QString path = baseUrl.path(QUrl::FullyEncoded);
    if (path.isEmpty()) path = QStringLiteral("/");
    while (path.size() > 1 && path.endsWith('/')) path.chop(1);
    for (const QString& part : relative.split('/')) {
        if (part.isEmpty()) continue;
        if (!path.endsWith('/')) path += QLatin1Char('/');
        path += QString::fromLatin1(QUrl::toPercentEncoding(part));
    }
    if (directory && !path.endsWith('/')) path += QLatin1Char('/');
    return QUrl(scheme + QStringLiteral("://") + host + portPart + path, QUrl::StrictMode);
}

QString relativePathFromHref(const QUrl& requestUrl, const QUrl& baseUrl, const QString& href) {
    const QString trimmed = href.trimmed();
    if (trimmed.isEmpty()) return {};
    const QUrl resolved = requestUrl.resolved(QUrl(trimmed));
    if (resolved.scheme() != requestUrl.scheme() || resolved.host() != requestUrl.host()) return {};
    QString basePath = baseUrl.path(QUrl::FullyDecoded);
    if (!basePath.endsWith('/')) basePath += QLatin1Char('/');
    QString path = resolved.path(QUrl::FullyDecoded);
    // Depth 1 includes the requested collection itself, even in an empty subfolder.
    if (resolved.adjusted(QUrl::StripTrailingSlash).path() ==
        requestUrl.adjusted(QUrl::StripTrailingSlash).path()) return {};
    if (path == basePath || path + QLatin1Char('/') == basePath) return {};
    if (!path.startsWith(basePath)) return {};
    QString relative = path.mid(basePath.size());
    while (relative.endsWith('/')) relative.chop(1);
    if (relative.isEmpty()) return {};
    return relative;
}

QDateTime parseDavDate(const QString& text) {
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) return {};
    QDateTime parsed = QDateTime::fromString(trimmed, Qt::RFC2822Date);
    if (!parsed.isValid()) parsed = QDateTime::fromString(trimmed, Qt::ISODate);
    return parsed;
}

void sortRemoteEntries(QVector<RemoteEntry>& entries) {
    std::sort(entries.begin(), entries.end(), [](const RemoteEntry& left, const RemoteEntry& right) {
        if (left.directory != right.directory) return left.directory;
        return QString::localeAwareCompare(left.name, right.name) < 0;
    });
}

QString httpStatusError(const int status, bool* authRequired) {
    if (status == 401 || status == 403) {
        if (authRequired) *authRequired = true;
        return QStringLiteral("The user name or password is wrong.");
    }
    if (status == 404) return QStringLiteral("That folder can't be found on the server.");
    if (status == 405) return QStringLiteral("The server does not allow WebDAV requests.");
    if (status >= 300 && status < 400) return QStringLiteral("The server redirected to another address.");
    return QStringLiteral("The server returned HTTP %1.").arg(status);
}

RemoteListing parseDavMultistatus(const QUrl& requestUrl, const QUrl& baseUrl, const QByteArray& body) {
    RemoteListing listing;
    QXmlStreamReader xml(body);
    qint64 used = -1, available = -1;
    bool inResponse = false;
    bool isDirectory = false;
    QString href;
    QString displayName;
    QString lengthText;
    QString modifiedText;
    QString versionText;
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement()) {
            const QString name = xml.name().toString();
            if (xml.namespaceUri() == QStringLiteral("urn:mega-vault") && name == "objects") {
                listing.nativeObjects = xml.readElementText() == "native-v1";
            } else if (xml.namespaceUri() == QStringLiteral("urn:mega-vault") && name == "empty") {
                listing.firstVault = xml.readElementText() == "true";
            } else if (xml.namespaceUri() == QStringLiteral("urn:mega-vault") && name == "keybox") {
                listing.keybox = xml.readElementText().toLatin1();
            } else if (xml.namespaceUri() == QStringLiteral("urn:mega-vault") && name == "sealed") {
                const auto keys = QJsonDocument::fromJson(xml.readElementText().toUtf8()).array();
                for (const auto& v : keys)
                    listing.encryptedKeys.insert(v.toString());
            } else if (xml.namespaceUri() == QStringLiteral("urn:mega-vault") && name == "vaults") {
                const auto names = QJsonDocument::fromJson(xml.readElementText().toUtf8());
                if (!names.isObject()) {
                    listing.error = QObject::tr("Invalid vault list.");
                    return listing;
                }
                listing.vaultManager = true;
                const auto catalog = names.object();
                for (auto it = catalog.begin(); it != catalog.end(); ++it)
                    listing.vaultNames.insert(it.key(), it.value().toString());
            } else if (xml.namespaceUri() == QStringLiteral("urn:mega-vault") && name == "session") {
                listing.vaultSession = xml.readElementText();
            } else if (name == QStringLiteral("response")) {
                used = available = -1;
                inResponse = true;
                isDirectory = false;
                href.clear();
                displayName.clear();
                lengthText.clear();
                modifiedText.clear();
                versionText.clear();
            } else if (inResponse) {
                if (name == QStringLiteral("collection")) {
                    isDirectory = true;
                } else if (name == QStringLiteral("href") && href.isEmpty()) {
                    href = xml.readElementText();
                } else if (name == QStringLiteral("displayname")) {
                    displayName = xml.readElementText();
                } else if (name == "manage" && xml.namespaceUri() == QStringLiteral("urn:mega-vault")) {
                    listing.canManage = xml.readElementText() == "trash-v1";
                } else if (name == "thumbs" && xml.namespaceUri() == QStringLiteral("urn:mega-vault")) {
                    if (!xml.readElementText().trimmed().isEmpty()) listing.thumbnails = true;
                } else if (name == QStringLiteral("getetag")) {
                    versionText = xml.readElementText().trimmed();
                } else if (name == "quota-used-bytes" || name == "quota-available-bytes") {
                    bool ok = false;
                    const auto value = xml.readElementText().toLongLong(&ok);
                    if (ok && value >= 0) {
                        if (name == "quota-used-bytes") used = value;
                        else available = value;
                    }
                } else if (name == QStringLiteral("getcontentlength")) {
                    lengthText = xml.readElementText();
                } else if (name == QStringLiteral("getlastmodified")) {
                    modifiedText = xml.readElementText();
                }
            }
        } else if (xml.isEndElement() && xml.name().toString() == QStringLiteral("response")) {
            if (!inResponse) continue;
            inResponse = false;
            if (used >= 0 && available >= 0 && requestUrl.resolved(QUrl(href)).adjusted(QUrl::StripTrailingSlash)
                    == requestUrl.adjusted(QUrl::StripTrailingSlash)) {
                listing.used = used;
                listing.available = available;
            }
            const QString relative = relativePathFromHref(requestUrl, baseUrl, href);
            if (relative.isEmpty()) continue;
            RemoteEntry entry;
            entry.path = relative;
            entry.directory = isDirectory || relative.endsWith('/');
            QString name = displayName.trimmed();
            if (name.isEmpty()) name = relative.section('/', -1);
            if (name.isEmpty()) name = relative;
            entry.name = name;
            bool sizeOk = false;
            const qlonglong size = lengthText.trimmed().toLongLong(&sizeOk);
            entry.size = sizeOk ? size : 0;
            entry.modified = parseDavDate(modifiedText);
            if (!versionText.isEmpty()) entry.version = versionText.toLatin1();
            listing.entries.append(entry);
        }
    }
    if (xml.hasError()) {
        listing.error = QStringLiteral("The WebDAV answer could not be read.");
        return listing;
    }
    sortRemoteEntries(listing.entries);
    return listing;
}

#ifdef Q_OS_WIN
constexpr wchar_t kWinHttpUserAgent[] = L"MegaVaultProtect/1.0 (network)";

struct WinHttpHandle {
    HINTERNET value{nullptr};
    ~WinHttpHandle() { if (value != nullptr) WinHttpCloseHandle(value); }
    explicit operator bool() const { return value != nullptr; }
};

QString winHttpStatusText(const DWORD status, bool* authRequired) {
    if (status == 401 || status == 403) {
        if (authRequired != nullptr) *authRequired = true;
        return QStringLiteral("The user name or password is wrong.");
    }
    if (status == 404) return QStringLiteral("That folder can't be found on the server.");
    if (status == 405) return QStringLiteral("The server does not allow WebDAV requests.");
    if (status >= 300 && status < 400) return QStringLiteral("The server redirected to another address.");
    return QStringLiteral("The server returned HTTP %1.").arg(status);
}

QString winHttpErrorText(const DWORD code) {
    switch (code) {
    case 12002: return QStringLiteral("The server isn't responding.");
    case 12007: return QStringLiteral("Can't find the server. Check the address and port.");
    case 12029: return QStringLiteral("Can't connect to the server. Check the address and port.");
    case 12030: return QStringLiteral("The connection to the server was lost.");
    case 12175:
    case 12038: return QStringLiteral("Windows could not verify the secure connection. For a self-signed certificate, edit this server in Network and verify its fingerprint.");
    default: return QStringLiteral("The WebDAV request failed (Windows error %1).").arg(code);
    }
}

QByteArray responseVersion(HINTERNET request) {
    wchar_t buffer[512]{};
    DWORD bytes = sizeof(buffer);
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_ETAG, WINHTTP_HEADER_NAME_BY_INDEX,
                             buffer, &bytes, WINHTTP_NO_HEADER_INDEX)) return {};
    return QString::fromWCharArray(buffer, int(bytes / sizeof(wchar_t))).toLatin1().trimmed();
}

DWORD readWinHttpResponse(HINTERNET request, QByteArray* body, QIODevice* file, const qint64 limit,
                          QString* error, const TransferControl* control = nullptr,
                          const std::function<void(qint64)>& onBytes = {}) {
    qint64 total = 0;
    QByteArray chunk(256 * 1024, Qt::Uninitialized);
    for (;;) {
        if (control != nullptr && !control->waitIfPaused()) {
            if (error) *error = QStringLiteral("Canceled.");
            return ERROR_CANCELLED;
        }
        DWORD read = 0;
        if (!WinHttpReadData(request, chunk.data(), DWORD(chunk.size()), &read)) {
            const auto code = GetLastError();
            if (error) *error = winHttpErrorText(code);
            return code;
        }
        if (read == 0) return 0;
        if (file != nullptr) {
            if (file->write(chunk.constData(), read) != read) {
                if (error) *error = QStringLiteral("Could not write the downloaded file.");
                return ERROR_WRITE_FAULT;
            }
        } else if (body != nullptr) {
            if (qint64(body->size()) + read > limit) {
                if (error) *error = QStringLiteral("The server listing is too large.");
                return ERROR_BUFFER_OVERFLOW;
            }
            body->append(chunk.constData(), int(read));
        }
        total += read;
        if (onBytes) onBytes(total);
    }
}

QString certificateSetting(const QUrl& url) {
    return QStringLiteral("network/trustedCertificates/%1_%2").arg(url.host().toLower()).arg(url.port(443));
}

// Query the endpoint anonymously before supplying account credentials.
QByteArray serverFingerprint(HINTERNET connection) {
    WinHttpHandle probe;
    probe.value = WinHttpOpenRequest(connection, L"HEAD", L"/", nullptr, WINHTTP_NO_REFERER,
                                     WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!probe.value) return {};
    DWORD flags = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_CN_INVALID;
    DWORD disable = WINHTTP_DISABLE_REDIRECTS;
    if (!WinHttpSetOption(probe.value, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable))
        || !WinHttpSetOption(probe.value, WINHTTP_OPTION_SECURITY_FLAGS, &flags, sizeof(flags))
        || !WinHttpSendRequest(probe.value, nullptr, 0, nullptr, 0, 0, 0)
        || !WinHttpReceiveResponse(probe.value, nullptr)) return {};
    PCCERT_CONTEXT cert = nullptr;
    DWORD length = sizeof(cert);
    if (!WinHttpQueryOption(probe.value, WINHTTP_OPTION_SERVER_CERT_CONTEXT, &cert, &length)
        || !cert) return {};
    const auto digest = QCryptographicHash::hash(QByteArray::fromRawData(
        reinterpret_cast<const char*>(cert->pbCertEncoded), int(cert->cbCertEncoded)),
        QCryptographicHash::Sha256).toHex();
    CertFreeCertificateContext(cert);
    return digest;
}

bool winHttpOpenRequest(const QUrl& url, const QString& verb, const QString& username,
                        const QString& password, const bool allowSelfSigned,
                        WinHttpHandle* session, WinHttpHandle* connection,
                        WinHttpHandle* request, QString* error) {
    Q_UNUSED(username)
    Q_UNUSED(password)
    const QString scheme = url.scheme().toLower();
    if (scheme != QStringLiteral("https") && scheme != QStringLiteral("http")) {
        if (error) *error = QStringLiteral("Unsupported WebDAV URL scheme.");
        return false;
    }
    const std::wstring host = url.host().toStdWString();
    const INTERNET_PORT port = static_cast<INTERNET_PORT>(url.port(scheme == QStringLiteral("https") ? 443 : 80));
    QString path = url.path(QUrl::FullyEncoded);
    if (path.isEmpty()) path = QStringLiteral("/");
    if (url.hasQuery()) path += QLatin1Char('?') + url.query(QUrl::FullyEncoded);
    const std::wstring widePath = path.toStdWString();
    const std::wstring wideVerb = verb.toStdWString();

    // The caller owns all three handles: closing the session here used to
    // invalidate the connection/request handles and every request failed with
    // ERROR_WINHTTP_OPERATION_CANCELLED (12017).
    session->value = WinHttpOpen(kWinHttpUserAgent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session->value) {
        if (error) *error = winHttpErrorText(GetLastError());
        return false;
    }
    WinHttpSetTimeouts(session->value, 10000, 10000, 20000, 20000);
    connection->value = WinHttpConnect(session->value, host.c_str(), port, 0);
    if (!connection->value) {
        if (error) *error = winHttpErrorText(GetLastError());
        return false;
    }
    const DWORD flags = scheme == QStringLiteral("https") ? WINHTTP_FLAG_SECURE : 0;
    request->value = WinHttpOpenRequest(connection->value, wideVerb.c_str(), widePath.c_str(),
        nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!request->value) {
        if (error) *error = winHttpErrorText(GetLastError());
        return false;
    }
    DWORD disable = WINHTTP_DISABLE_REDIRECTS;
    if (!WinHttpSetOption(request->value, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable))) {
        if (error) *error = winHttpErrorText(GetLastError());
        return false;
    }
    if (allowSelfSigned && scheme == QStringLiteral("https")) {
        const auto expected = QSettings().value(certificateSetting(url)).toByteArray();
        if (expected.size() != 64 || serverFingerprint(connection->value) != expected) {
            if (error) *error = QObject::tr("Certificate verification failed. Check the fingerprint in Edit connected vault.");
            return false;
        }
        DWORD security = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_CN_INVALID;
        WinHttpSetOption(request->value, WINHTTP_OPTION_SECURITY_FLAGS, &security, sizeof(security));
    }
    return true;
}

#endif

#ifndef Q_OS_WIN
RemoteListing qtDavList(const NetworkLocation& location, const QString& path, const QString& password) {
    RemoteListing listing;
    listing.path = path;
    const QUrl base(location.address);
    const QUrl url = webDavUrl(location.address, path, true);
    if (!url.isValid()) {
        listing.error = QStringLiteral("The WebDAV address is not valid.");
        return listing;
    }
    QNetworkAccessManager manager;
    configureNetworkProxy(&manager);
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("MegaVaultProtect/1.0 (network)"));
    request.setRawHeader("Depth", "1");
    request.setRawHeader("Content-Type", "application/xml; charset=utf-8");
    const QByteArray auth = basicAuthHeader(location.username, password);
    if (!auth.isEmpty()) request.setRawHeader("Authorization", auth);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    static const QByteArray body =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
        "<d:propfind xmlns:d=\"DAV:\" xmlns:m=\"urn:mega-vault\"><d:prop><d:displayname/><d:resourcetype/>"
        "<d:getcontentlength/><d:getlastmodified/><d:getetag/><d:quota-used-bytes/><d:quota-available-bytes/>"
        "<m:thumbs/></d:prop></d:propfind>";
    auto* reply = manager.sendCustomRequest(request, QByteArrayLiteral("PROPFIND"), body);
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(reply, &QNetworkReply::sslErrors, &loop,
        [reply, &listing](const QList<QSslError>& errors) {
            WebDavTrust::session().check(reply, errors, &listing.unverifiedCertificate);
        });
    loop.exec();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QString networkError = reply->error() != QNetworkReply::NoError
        ? reply->errorString() : QString();
    const QByteArray response = reply->readAll();
    reply->deleteLater();
    if (status == 401 || status == 403) {
        listing.authRequired = true;
        listing.error = httpStatusError(status, nullptr);
        return listing;
    }
    if (status != 207 && status != 200) {
        listing.error = status > 0 ? httpStatusError(status, nullptr)
            : (networkError.isEmpty() ? QStringLiteral("The server could not be reached.") : networkError);
        return listing;
    }
    RemoteListing parsed = parseDavMultistatus(url, base, response);
    parsed.path = path;
    return parsed;
}

RemoteTransfer qtDavDownload(const NetworkLocation& location, const QString& remotePath,
                             const QString& password, const QString& destination,
                              QIODevice* sink = nullptr, QByteArray* version = nullptr,
                              const TransferControl* control = nullptr,
                              const std::function<void(qint64, qint64)>& progress = {}) {
    RemoteTransfer result;
    const QUrl url = webDavUrl(location.address, remotePath, false);
    if (!url.isValid()) {
        result.error = QStringLiteral("The WebDAV address is not valid.");
        return result;
    }
    if (!sink) QDir().mkpath(QFileInfo(destination).absolutePath());
    QFile file(destination);
    if (!sink && !file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        result.error = QStringLiteral("Could not write %1.").arg(destination);
        return result;
    }
    QNetworkAccessManager manager;
    configureNetworkProxy(&manager);
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("MegaVaultProtect/1.0 (network)"));
    const QByteArray auth = basicAuthHeader(location.username, password);
    if (!auth.isEmpty()) request.setRawHeader("Authorization", auth);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    auto* reply = manager.get(request);
    bool writeFailed = false;
    bool canceled = false;
    qint64 written = 0;
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::sslErrors, &loop,
        [reply](const QList<QSslError>& errors) {
            WebDavTrust::session().check(reply, errors);
        });
    QObject::connect(reply, &QNetworkReply::readyRead, &loop, [&] {
        if (control != nullptr && !control->waitIfPaused()) {
            canceled = true;
            reply->abort();
            return;
        }
        const QByteArray chunk = reply->readAll();
        if ((sink ? sink : &file)->write(chunk) != chunk.size()) {
            writeFailed = true;
            reply->abort();
            return;
        }
        written += chunk.size();
        if (progress) progress(written, reply->header(QNetworkRequest::ContentLengthHeader).toLongLong());
    });
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QString networkError = reply->error() != QNetworkReply::NoError
        ? reply->errorString() : QString();
    const QByteArray tail = reply->readAll();
    if (!tail.isEmpty() && (sink ? sink : &file)->write(tail) != tail.size()) writeFailed = true;
    if (version) *version = reply->rawHeader("ETag");
    reply->deleteLater();
    file.close();
    if (canceled) {
        if (!sink) QFile::remove(destination);
        result.error = QStringLiteral("Canceled.");
        return result;
    }
    if (writeFailed) {
        if (!sink) QFile::remove(destination);
        result.error = QStringLiteral("Could not write the downloaded file.");
        return result;
    }
    if (status == 401 || status == 403) {
        if (!sink) QFile::remove(destination);
        result.authRequired = true;
        result.error = httpStatusError(status, nullptr);
        return result;
    }
    if (status != 200) {
        if (!sink) QFile::remove(destination);
        result.error = status > 0 ? httpStatusError(status, nullptr)
            : (networkError.isEmpty() ? QStringLiteral("The server could not be reached.") : networkError);
        return result;
    }
    result.ok = true;
    return result;
}
#endif

#ifdef Q_OS_WIN
RemoteListing winDavList(const NetworkLocation& location, const QString& path, const QString& password) {
    RemoteListing listing;
    listing.path = path;
    const QUrl url = webDavUrl(location.address, path, true);
    WinHttpHandle session, connection, request;
    QString error;
    if (!winHttpOpenRequest(url, QStringLiteral("PROPFIND"), location.username, password,
            location.allowSelfSigned, &session, &connection, &request, &error)) {
        listing.error = error;
        return listing;
    }
    QString headers;
    const QByteArray auth = basicAuthHeader(location.username, password);
    if (!auth.isEmpty()) headers += QStringLiteral("Authorization: ") + QString::fromLatin1(auth) + QStringLiteral("\r\n");
    headers += QStringLiteral("Depth: 1\r\nContent-Type: application/xml; charset=utf-8\r\n");
    const std::wstring wideHeaders = headers.toStdWString();
    static const QByteArray body =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
        "<d:propfind xmlns:d=\"DAV:\" xmlns:m=\"urn:mega-vault\"><d:prop><d:displayname/><d:resourcetype/>"
        "<d:getcontentlength/><d:getlastmodified/><d:getetag/><d:quota-used-bytes/><d:quota-available-bytes/>"
        "<m:thumbs/></d:prop></d:propfind>";
    const wchar_t* headerPtr = wideHeaders.empty() ? nullptr : wideHeaders.c_str();
    const DWORD headerLength = wideHeaders.empty() ? 0 : static_cast<DWORD>(-1L);
    if (!WinHttpSendRequest(request.value, headerPtr, headerLength,
            const_cast<char*>(body.constData()), static_cast<DWORD>(body.size()),
            static_cast<DWORD>(body.size()), 0)
        || !WinHttpReceiveResponse(request.value, nullptr)) {
        listing.error = winHttpErrorText(GetLastError());
        return listing;
    }
    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX)) {
        listing.error = winHttpErrorText(GetLastError());
        return listing;
    }
    if (status == 401 || status == 403) {
        listing.authRequired = true;
        listing.error = winHttpStatusText(status, nullptr);
        return listing;
    }
    if (status != 207 && status != 200) {
        listing.error = winHttpStatusText(status, nullptr);
        return listing;
    }
    QByteArray response;
    if (readWinHttpResponse(request.value, &response, nullptr, 16 * 1024 * 1024, &error) != 0) {
        listing.error = error;
        return listing;
    }
    RemoteListing parsed = parseDavMultistatus(url, QUrl(location.address), response);
    parsed.path = path;
    return parsed;
}

RemoteTransfer winDavDownload(const NetworkLocation& location, const QString& remotePath,
                              const QString& password, const QString& destination,
                              QIODevice* sink = nullptr, QByteArray* version = nullptr,
                              const TransferControl* control = nullptr,
                              const std::function<void(qint64, qint64)>& progress = {}) {
    RemoteTransfer result;
    const QUrl url = webDavUrl(location.address, remotePath, false);
    WinHttpHandle session, connection, request;
    QString error;
    if (!winHttpOpenRequest(url, QStringLiteral("GET"), location.username, password,
            location.allowSelfSigned, &session, &connection, &request, &error)) {
        result.error = error;
        return result;
    }
    QString headers;
    const QByteArray auth = basicAuthHeader(location.username, password);
    if (!auth.isEmpty()) headers += QStringLiteral("Authorization: ") + QString::fromLatin1(auth) + QStringLiteral("\r\n");
    const std::wstring wideHeaders = headers.toStdWString();
    const wchar_t* headerPtr = wideHeaders.empty() ? nullptr : wideHeaders.c_str();
    const DWORD headerLength = wideHeaders.empty() ? 0 : static_cast<DWORD>(-1L);
    if (!WinHttpSendRequest(request.value, headerPtr, headerLength,
            WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
        || !WinHttpReceiveResponse(request.value, nullptr)) {
        result.error = winHttpErrorText(GetLastError());
        return result;
    }
    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX)) {
        result.error = winHttpErrorText(GetLastError());
        return result;
    }
    if (status == 401 || status == 403) {
        result.authRequired = true;
        result.error = winHttpStatusText(status, nullptr);
        return result;
    }
    if (status != 200) {
        result.error = winHttpStatusText(status, nullptr);
        return result;
    }
    if (!sink) QDir().mkpath(QFileInfo(destination).absolutePath());
    QFile file(destination);
    if (!sink && !file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        result.error = QStringLiteral("Could not write %1.").arg(destination);
        return result;
    }
    if (version) *version = responseVersion(request.value);
    qint64 expectedTotal = -1;
    {
        wchar_t lengthBuffer[64]{};
        DWORD lengthSize = sizeof(lengthBuffer);
        if (WinHttpQueryHeaders(request.value, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX,
                lengthBuffer, &lengthSize, WINHTTP_NO_HEADER_INDEX)) {
            bool ok = false;
            const auto parsed = QString::fromWCharArray(lengthBuffer).toLongLong(&ok);
            if (ok) expectedTotal = parsed;
        }
    }
    DWORD readError = readWinHttpResponse(request.value, nullptr, sink ? sink : &file, 0, &error,
        control, [&](qint64 done) { if (progress) progress(done, expectedTotal); });
    file.close();
    if (readError != 0) {
        if (!sink) QFile::remove(destination);
        result.error = error.isEmpty() ? QStringLiteral("The download failed.") : error;
        return result;
    }
    result.ok = true;
    return result;
}
#endif

struct RangeRead {
    bool ok{false};
    bool authRequired{false};
    bool ranged{false};
    int status{0};
    QByteArray body;
    QByteArray validator;
    QByteArray contentType;
    qint64 total{-1};
    QString error;
};

QString rangeHeaderValue(const qint64 offset, const qint64 length) {
    const auto start = std::max<qint64>(0, offset);
    if (length == 0) return QStringLiteral("bytes=%1-%1").arg(start);
    if (length < 0) return QStringLiteral("bytes=%1-").arg(start);
    return QStringLiteral("bytes=%1-%2").arg(start).arg(start + length - 1);
}

qint64 contentRangeTotal(const QByteArray& header, qint64* first = nullptr, qint64* last = nullptr) {
    const QString text = QString::fromLatin1(header).trimmed();
    if (!text.startsWith(QStringLiteral("bytes "), Qt::CaseInsensitive)) return -1;
    const QString span = text.mid(6).trimmed();
    const int slash = span.indexOf('/');
    if (slash < 0) return -1;
    const QString range = span.left(slash).trimmed();
    const QString totalText = span.mid(slash + 1).trimmed();
    if (range != QStringLiteral("*")) {
        const QStringList bounds = range.split('-');
        if (bounds.size() == 2) {
            if (first) *first = bounds.at(0).toLongLong();
            if (last) *last = bounds.at(1).toLongLong();
        }
    }
    bool ok = false;
    const qint64 total = totalText == QStringLiteral("*") ? -1 : totalText.toLongLong(&ok);
    return ok ? total : -1;
}

#ifdef Q_OS_WIN
QByteArray winHttpHeaderText(HINTERNET request, DWORD field) {
    DWORD size = 0;
    WinHttpQueryHeaders(request, field, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &size, WINHTTP_NO_HEADER_INDEX);
    if (!size) return {};
    std::wstring text(size / sizeof(wchar_t) + 1, L'\0');
    if (!WinHttpQueryHeaders(request, field, WINHTTP_HEADER_NAME_BY_INDEX, text.data(), &size, WINHTTP_NO_HEADER_INDEX)) return {};
    return QString::fromWCharArray(text.c_str()).toLatin1().trimmed();
}

RangeRead winRangeRead(const NetworkLocation& location, const QString& password,
                       const QString& remotePath, const qint64 offset, const qint64 length,
                       const int thumbnailMax = 0, const QByteArray& expectedValidator = {}) {
    RangeRead result;
    const QUrl url = webDavUrl(location.address, remotePath, false);
    WinHttpHandle session, connection, request;
    QString error;
    if (!winHttpOpenRequest(url, QStringLiteral("GET"), location.username, password,
            location.allowSelfSigned, &session, &connection, &request, &error)) {
        result.error = error;
        return result;
    }
    QByteArray headers;
    const QByteArray auth = basicAuthHeader(location.username, password);
    if (!auth.isEmpty()) headers += "Authorization: " + auth + "\r\n";
    headers += "Range: " + rangeHeaderValue(offset, length).toLatin1() + "\r\n";
    headers += "Accept-Encoding: identity\r\n";
    if (!expectedValidator.isEmpty()) headers += "If-Range: " + expectedValidator + "\r\n";
    if (thumbnailMax > 0) headers += "X-MVP-Thumbnail: " + QByteArray::number(thumbnailMax) + "\r\n";
    const std::wstring wide = QString::fromLatin1(headers).toStdWString();
    if (!WinHttpSendRequest(request.value, wide.c_str(), -1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
        || !WinHttpReceiveResponse(request.value, nullptr)) {
        result.error = winHttpErrorText(GetLastError());
        return result;
    }
    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) {
        result.error = winHttpErrorText(GetLastError());
        return result;
    }
    result.status = static_cast<int>(status);
    result.validator = responseVersion(request.value);
    result.contentType = winHttpHeaderText(request.value, WINHTTP_QUERY_CONTENT_TYPE);
    const QByteArray contentRange = winHttpHeaderText(request.value, WINHTTP_QUERY_CONTENT_RANGE);
    result.total = contentRangeTotal(contentRange);
    if (status == 401 || status == 403) {
        result.authRequired = true;
        result.error = winHttpStatusText(status, nullptr);
        return result;
    }
    if (status == 416) {
        if (result.total == 0) {
            result.ok = true;
            result.ranged = true;
            return result;
        }
        result.error = QStringLiteral("That byte range is not available.");
        return result;
    }
    if (status != 200 && status != 206) {
        result.error = winHttpStatusText(status, nullptr);
        return result;
    }
    if (!expectedValidator.isEmpty() && !result.validator.isEmpty()
        && result.validator != expectedValidator) {
        result.error = QStringLiteral("This file changed on the server. Refresh the folder and try again.");
        return result;
    }
    result.ranged = status == 206;
    const QByteArray lengthText = winHttpHeaderText(request.value, WINHTTP_QUERY_CONTENT_LENGTH);
    bool lengthOk = false;
    const qint64 contentLength = lengthText.toLongLong(&lengthOk);
    if (result.total < 0 && status == 200 && lengthOk) result.total = contentLength;
    qint64 skip = (status == 200 && offset > 0) ? offset : 0;
    qint64 want = length > 0 ? length : (length == 0 ? 1 : -1);
    if (length < 0) {
        // Unbounded read is only used by callers that cap the response size.
        want = 64LL * 1024 * 1024;
    }
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.value, &available)) {
            result.error = winHttpErrorText(GetLastError());
            return result;
        }
        if (available == 0) break;
        const qint64 needed = (want >= 0 || skip > 0) ? (skip + std::max<qint64>(0, want < 0 ? 0 : want)) : -1;
        DWORD chunkSize = available;
        if (needed > 0 && static_cast<qint64>(chunkSize) > needed)
            chunkSize = static_cast<DWORD>(needed);
        if (chunkSize == 0) chunkSize = available;
        QByteArray chunk(static_cast<int>(chunkSize), '\0');
        DWORD read = 0;
        if (!WinHttpReadData(request.value, chunk.data(), chunkSize, &read)) {
            result.error = winHttpErrorText(GetLastError());
            return result;
        }
        chunk.resize(static_cast<int>(read));
        if (skip > 0) {
            const qint64 cut = std::min<qint64>(skip, chunk.size());
            chunk.remove(0, static_cast<int>(cut));
            skip -= cut;
        }
        if (want >= 0) {
            if (chunk.size() > want) chunk.truncate(static_cast<int>(want));
            want -= chunk.size();
        }
        if (!chunk.isEmpty()) result.body.append(chunk);
        if (want == 0) break;
    }
    result.ok = true;
    return result;
}
#endif

#ifndef Q_OS_WIN
RangeRead qtRangeRead(const NetworkLocation& location, const QString& password,
                      const QString& remotePath, qint64 offset, qint64 length,
                      const int thumbnailMax = 0, const QByteArray& expectedValidator = {}) {
    RangeRead result;
    const QUrl url = webDavUrl(location.address, remotePath, false);
    if (!url.isValid()) {
        result.error = QStringLiteral("The WebDAV address is not valid.");
        return result;
    }
    QNetworkAccessManager manager;
    configureNetworkProxy(&manager);
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("MegaVaultProtect/1.0 (network)"));
    const QByteArray auth = basicAuthHeader(location.username, password);
    if (!auth.isEmpty()) request.setRawHeader("Authorization", auth);
    request.setRawHeader("Range", rangeHeaderValue(offset, length).toLatin1());
    request.setRawHeader("Accept-Encoding", "identity");
    if (!expectedValidator.isEmpty()) request.setRawHeader("If-Range", expectedValidator);
    if (thumbnailMax > 0) request.setRawHeader("X-MVP-Thumbnail", QByteArray::number(thumbnailMax));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    auto* reply = manager.get(request);
    reply->setReadBufferSize(256 * 1024);
    qint64 skip = 0;
    bool skippedInit = false;
    qint64 want = length > 0 ? length : (length == 0 ? 1 : 64LL * 1024 * 1024);
    bool bounded = true;
    bool readFinished = false;
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::sslErrors, &loop,
        [reply](const QList<QSslError>& errors) {
            WebDavTrust::session().check(reply, errors);
        });
    QObject::connect(reply, &QNetworkReply::readyRead, &loop, [&] {
        if (readFinished) { reply->readAll(); return; }
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        // A server that ignored Range streams from zero. Only skip the prefix
        // when it actually sent the whole object; bounded reads stop early.
        if (!skippedInit) {
            skippedInit = true;
            skip = (status == 200 && offset > 0) ? offset : 0;
        }
        QByteArray chunk = reply->readAll();
        if (skip > 0) {
            const int cut = static_cast<int>(std::min<qint64>(skip, chunk.size()));
            chunk.remove(0, cut);
            skip -= cut;
        }
        if (bounded && chunk.size() > want) chunk.truncate(static_cast<int>(want));
        if (!chunk.isEmpty()) result.body.append(chunk);
        if (bounded) {
            want -= chunk.size();
            if (want <= 0) {
                readFinished = true;
                result.ranged = status == 206;
                reply->abort();
            }
        }
    });
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    result.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    result.validator = reply->hasRawHeader("ETag") ? reply->rawHeader("ETag") : reply->rawHeader("Last-Modified");
    result.contentType = reply->rawHeader("Content-Type");
    const QByteArray contentRange = reply->rawHeader("Content-Range");
    result.total = contentRangeTotal(contentRange);
    const bool networkFailed = !readFinished && reply->error() != QNetworkReply::NoError;
    const QString networkError = reply->errorString();
    if (result.status == 401 || result.status == 403) {
        result.authRequired = true;
        result.error = httpStatusError(result.status, nullptr);
    } else if (result.status == 416) {
        if (result.total == 0) {
            result.ok = true;
            result.ranged = true;
        } else {
            result.error = QStringLiteral("That byte range is not available.");
        }
    } else if (result.status != 200 && result.status != 206) {
        result.error = result.status > 0 ? httpStatusError(result.status, nullptr)
            : (networkError.isEmpty() ? QStringLiteral("The server could not be reached.") : networkError);
    } else if (result.status == 0) {
        result.error = networkError.isEmpty() ? QStringLiteral("The server could not be reached.") : networkError;
    } else if (networkFailed) {
        result.error = networkError;
    } else if (!expectedValidator.isEmpty() && !result.validator.isEmpty()
               && result.validator != expectedValidator) {
        result.error = QStringLiteral("This file changed on the server. Refresh the folder and try again.");
    } else {
        result.ranged = result.status == 206;
        if (result.total < 0 && result.status == 200) {
            bool lengthOk = false;
            const auto lengthHeader = reply->header(QNetworkRequest::ContentLengthHeader).toLongLong(&lengthOk);
            if (lengthOk) result.total = lengthHeader;
        }
        result.ok = true;
    }
    reply->deleteLater();
    return result;
}
#endif

bool localToken(const QString& password);
RangeRead nativeRange(const QString&, const QString&, qint64, qint64, const QByteArray&);
RemoteListing nativeList(const QString&,const QString&);
RemoteTransfer nativeDownload(const QString&,const QString&,const QString&,QIODevice*,QByteArray*,
        const TransferControl*,const std::function<void(qint64,qint64)>&,const QByteArray&);
RemoteTransfer nativePut(const QString&,const QString&,const QString&,QIODevice*,bool,const QByteArray&,
        QByteArray*,const TransferControl*,const std::function<void(qint64)>&);
RangeRead readRemoteRange(const NetworkLocation& location, const QString& password,
                          const QString& remotePath, const qint64 offset, const qint64 length,
                          const int thumbnailMax = 0, const QByteArray& expectedValidator = {}) {
    if (localToken(password)) {
        if (thumbnailMax) {
            RangeRead denied;
            denied.error = QObject::tr("Use the local encrypted viewer for thumbnails.");
            return denied;
        }
        return nativeRange(password, remotePath, offset, length, expectedValidator);
    }
    if (location.protocol == QStringLiteral("smb")) {
        RangeRead result;
        if (thumbnailMax > 0) {
            result.error = QStringLiteral("Thumbnail endpoint is unavailable.");
            return result;
        }
        QString base = location.address;
        while (base.endsWith('\\') || base.endsWith('/')) base.chop(1);
        QString relative = remotePath;
        relative.replace('/', '\\');
        const QString full = relative.isEmpty() ? base : base + QLatin1Char('\\') + relative;
        QFile file(full);
        if (!file.open(QIODevice::ReadOnly)) {
            result.error = QStringLiteral("The shared file could not be opened.");
            return result;
        }
        result.total = file.size();
        result.validator = QByteArray::number(result.total) + "-"
            + QByteArray::number(QFileInfo(full).lastModified().toMSecsSinceEpoch());
        result.ranged = true;
        if (!expectedValidator.isEmpty() && result.validator != expectedValidator) {
            result.error = QStringLiteral("This file changed on the server while it was open.");
            return result;
        }
        if (!file.seek(std::max<qint64>(0, offset))) {
            result.error = QStringLiteral("The shared file could not be read.");
            return result;
        }
        const qint64 want = length > 0 ? length : (length == 0 ? 1 : 64LL * 1024 * 1024);
        result.body = file.read(want);
        result.ok = true;
        return result;
    }
    if (location.protocol != QStringLiteral("webdav")) {
        RangeRead result;
        result.error = QStringLiteral("Unsupported network protocol.");
        return result;
    }
#ifdef Q_OS_WIN
    return winRangeRead(location, password, remotePath, offset, length, thumbnailMax, expectedValidator);
#else
    return qtRangeRead(location, password, remotePath, offset, length, thumbnailMax, expectedValidator);
#endif
}

} // namespace

QVector<NetworkLocation> loadNetworkLocations() {
    QVector<NetworkLocation> result;
    const QByteArray raw = QSettings().value(QString::fromLatin1(kLocationsKey)).toByteArray();
    const auto document = QJsonDocument::fromJson(raw);
    if (!document.isArray()) return result;
    for (const auto& value : document.array()) {
        if (!value.isObject()) continue;
        const auto object = value.toObject();
        NetworkLocation location;
        location.id = object.value(QStringLiteral("id")).toString();
        location.name = object.value(QStringLiteral("name")).toString();
        location.protocol = object.value(QStringLiteral("protocol")).toString();
        location.address = object.value(QStringLiteral("address")).toString();
        location.username = object.value(QStringLiteral("username")).toString();
        location.remember = object.value(QStringLiteral("remember")).toBool();
        location.allowSelfSigned = object.value(QStringLiteral("allowSelfSigned")).toBool();
        if (location.id.isEmpty() || location.address.isEmpty()) continue;
        if (location.protocol != QStringLiteral("webdav") && location.protocol != QStringLiteral("smb")) continue;
        if (location.name.isEmpty()) location.name = defaultLocationName(location);
        result.append(location);
    }
    return result;
}

bool saveNetworkLocations(const QVector<NetworkLocation>& locations, QString* error) {
    QJsonArray array;
    for (const auto& location : locations) {
        array.append(QJsonObject{
            {QStringLiteral("id"), location.id},
            {QStringLiteral("name"), location.name},
            {QStringLiteral("protocol"), location.protocol},
            {QStringLiteral("address"), location.address},
            {QStringLiteral("username"), location.username},
            {QStringLiteral("remember"), location.remember},
            {QStringLiteral("allowSelfSigned"), location.allowSelfSigned},
        });
    }
    QSettings store;
    store.setValue(QString::fromLatin1(kLocationsKey),
        QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact)));
    store.sync();
    if (store.status() != QSettings::NoError) {
        if (error) *error = QStringLiteral("Cannot save network locations.");
        return false;
    }
    return true;
}

void setNetworkSessionPassword(const QString& id, const QString& password) {
    if (id.isEmpty()) return;
    sessionPasswords().insert(id, password);
}

bool lookupNetworkPassword(const NetworkLocation& location, QString* password, QString* error) {
    if (error) error->clear();
    if (location.id.isEmpty()) return false;
    const auto session = sessionPasswords().constFind(location.id);
    if (session != sessionPasswords().constEnd()) {
        if (password) *password = session.value();
        return true;
    }
    if (!location.remember) return false;
    const auto entries = loadCredentialMap();
    const auto entry = entries.constFind(location.id);
    if (entry == entries.constEnd()) return false;
    const auto object = entry.value();
    if (!location.username.isEmpty()
        && object.value(QStringLiteral("username")).toString() != location.username) {
        return false;
    }
    if (password) *password = object.value(QStringLiteral("password")).toString();
    return true;
}

void clearNetworkSessionPasswords() {
    sessionPasswords().clear();
}

bool rememberNetworkCredential(const NetworkLocation& location, const QString& password, QString* error) {
    if (error) error->clear();
    if (location.id.isEmpty()) return false;
    auto entries = loadCredentialMap();
    entries.insert(location.id, QJsonObject{
        {QStringLiteral("username"), location.username},
        {QStringLiteral("password"), password},
    });
    return saveCredentialMap(entries, error);
}

void forgetNetworkCredential(const QString& id) {
    sessionPasswords().remove(id);
    auto entries = loadCredentialMap();
    if (entries.remove(id) > 0) saveCredentialMap(entries, nullptr);
}

bool connectSmb(const NetworkLocation& location, const QString& password, QString* error) {
    if (error) error->clear();
#ifdef Q_OS_WIN
    std::wstring remote = location.address.toStdWString();
    NETRESOURCEW resource{};
    resource.dwType = RESOURCETYPE_DISK;
    resource.lpRemoteName = remote.data();
    const std::wstring username = location.username.toStdWString();
    const std::wstring secret = password.toStdWString();
    const DWORD result = WNetAddConnection2W(&resource,
        password.isEmpty() ? nullptr : secret.c_str(),
        location.username.isEmpty() ? nullptr : username.c_str(), 0);
    if (result == NO_ERROR) return true;
    QString message;
    switch (result) {
    case 5:
    case 86:
    case 1326:
    case 2202:
        message = QStringLiteral("The user name or password is wrong.");
        break;
    case 1219:
        message = QStringLiteral("This server is already connected with another account. Disconnect that first.");
        break;
    case 53:
    case 67:
        message = QStringLiteral("That shared folder can't be found.");
        break;
    default:
        message = QStringLiteral("Windows could not connect to the shared folder (error %1).").arg(result);
        break;
    }
    if (error) *error = message;
    return false;
#else
    Q_UNUSED(location)
    Q_UNUSED(password)
    if (error) *error = QStringLiteral("Shared folders (SMB) are available on Windows only.");
    return false;
#endif
}

RemoteListing listRemoteDirectory(const NetworkLocation& location, const QString& path,
                                  const QString& password) {
    if (localToken(password)) return nativeList(password,path);
    RemoteListing listing;
    listing.path = path;
    if (location.protocol == QStringLiteral("webdav")) {
#ifdef Q_OS_WIN
        return winDavList(location, path, password);
#else
        return qtDavList(location, path, password);
#endif
    }
    if (location.protocol == QStringLiteral("smb")) {
#ifdef Q_OS_WIN
        QString base = location.address;
        while (base.endsWith('\\') || base.endsWith('/')) base.chop(1);
        QString relative = path;
        relative.replace('/', '\\');
        QString full = relative.isEmpty() ? base : base + QLatin1Char('\\') + relative;
        QDir dir(full);
        if (!dir.exists()) {
            QString connectError;
            if (!connectSmb(location, password, &connectError)) {
                listing.error = connectError;
                return listing;
            }
            dir = QDir(full);
        }
        if (!dir.exists()) {
            listing.error = QStringLiteral("That folder can't be found on the server.");
            return listing;
        }
        ULARGE_INTEGER free{}, total{};
        const auto directory = (QDir::toNativeSeparators(full) + "\\").toStdWString();
        if (GetDiskFreeSpaceExW(directory.c_str(), &free, &total, nullptr) && total.QuadPart >= free.QuadPart) {
            listing.used = total.QuadPart - free.QuadPart;
            listing.available = free.QuadPart;
        }
        const auto infos = dir.entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot,
            QDir::DirsFirst | QDir::Name | QDir::IgnoreCase);
        for (const auto& info : infos) {
            RemoteEntry entry;
            entry.name = info.fileName();
            entry.path = path.isEmpty() ? entry.name : path + QLatin1Char('/') + entry.name;
            entry.directory = info.isDir();
            entry.size = entry.directory ? 0 : info.size();
            entry.modified = info.lastModified();
            entry.version = QByteArray::number(entry.size) + "-"
                + QByteArray::number(entry.modified.toMSecsSinceEpoch());
            listing.entries.append(entry);
        }
        return listing;
#else
        Q_UNUSED(password)
        listing.error = QStringLiteral("Shared folders (SMB) are available on Windows only.");
        return listing;
#endif
    }
    listing.error = QStringLiteral("Unsupported network protocol.");
    return listing;
}

RemoteTransfer downloadRemoteFile(const NetworkLocation& location, const QString& remotePath,
                                  const QString& password, const QString& destination) {
    RemoteTransfer result;
    if (localToken(password)) return nativeDownload(password, remotePath, destination, nullptr, nullptr, nullptr, {}, {});
    if (location.protocol == QStringLiteral("webdav")) {
#ifdef Q_OS_WIN
        return winDavDownload(location, remotePath, password, destination);
#else
        return qtDavDownload(location, remotePath, password, destination);
#endif
    }
    if (location.protocol == QStringLiteral("smb")) {
#ifdef Q_OS_WIN
        QString base = location.address;
        while (base.endsWith('\\') || base.endsWith('/')) base.chop(1);
        QString relative = remotePath;
        relative.replace('/', '\\');
        const QString source = relative.isEmpty() ? base : base + QLatin1Char('\\') + relative;
        QDir().mkpath(QFileInfo(destination).absolutePath());
        QFile::remove(destination);
        if (!QFile::copy(source, destination)) {
            QString connectError;
            if (connectSmb(location, password, &connectError)) {
                QFile::remove(destination);
                if (QFile::copy(source, destination)) {
                    result.ok = true;
                    return result;
                }
            }
            result.error = connectError.isEmpty()
                ? QStringLiteral("The file could not be copied from the shared folder.")
                : connectError;
            return result;
        }
        result.ok = true;
        return result;
#else
        Q_UNUSED(password)
        Q_UNUSED(destination)
        result.error = QStringLiteral("Shared folders (SMB) are available on Windows only.");
        return result;
#endif
    }
    result.error = QStringLiteral("Unsupported network protocol.");
    return result;
}

QString networkCacheDirectory(const QString& locationId) {
    QString base = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (base.isEmpty()) base = QDir::tempPath();
    const QString key = QString::fromLatin1(
        QCryptographicHash::hash(locationId.toUtf8(), QCryptographicHash::Sha256).toHex().left(32));
    const QString dir = QDir(base).filePath(QStringLiteral("network/") + key);
    QDir().mkpath(dir);
    return dir;
}

QByteArray fetchRemoteRange(const NetworkLocation& location, const QString& password,
    const QString& path, qint64 offset, qint64 length, QString* error, bool* authRequired,
    bool* rangeHonoured) {
    if (error) error->clear();
    if (authRequired) *authRequired = false;
    if (rangeHonoured) *rangeHonoured = false;
    const RangeRead response = readRemoteRange(location, password, path, offset, length);
    if (authRequired) *authRequired = response.authRequired;
    if (rangeHonoured) *rangeHonoured = response.ranged || location.protocol == QStringLiteral("smb");
    if (!response.ok) {
        if (error) *error = response.error;
        return {};
    }
    return response.body;
}

bool remoteSupportsRanges(const NetworkLocation& location, const QString& password,
    const RemoteEntry& entry, QString* error, bool* authRequired) {
    if (error) error->clear();
    if (authRequired) *authRequired = false;
    if (location.protocol == QStringLiteral("smb")) return true;
    const RangeRead response = readRemoteRange(location, password, entry.path, 0, 1);
    if (authRequired) *authRequired = response.authRequired;
    if (!response.ok) {
        if (error) *error = response.error;
        return false;
    }
    if (response.ranged || (response.status == 416 && response.total == 0)) return true;
    if (error) *error = QStringLiteral("This server does not support byte-range requests.");
    return false;
}

QImage fetchRemoteThumbnail(const NetworkLocation& location, const QString& password,
    const QString& path, int maxEdge, QString* error) {
    if (error) error->clear();
    if (location.protocol == QStringLiteral("smb")) {
        if (error) *error = QStringLiteral("Thumbnail endpoint is unavailable.");
        return {};
    }
    const RangeRead response = readRemoteRange(location, password, path, 0,
        8LL * 1024 * 1024, std::clamp(maxEdge, 32, 1024));
    if (!response.ok) {
        if (error) *error = response.error;
        return {};
    }
    if (response.body.isEmpty()) {
        if (error) *error = QStringLiteral("No thumbnail.");
        return {};
    }
    QImage image;
    if (!image.loadFromData(response.body)) {
        if (error) *error = QStringLiteral("No thumbnail.");
        return {};
    }
    if (maxEdge > 0 && (image.width() > maxEdge || image.height() > maxEdge))
        image = image.scaled(maxEdge, maxEdge, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    return image;
}

namespace {

// Blocking, bounded random-access ByteSource for thumbnail/metadata probes.
// One 1 MiB window is fetched per miss; the probe never downloads a whole
// large video just to decode its first frame.
class ProbeByteSource final : public ByteSource {
public:
    ProbeByteSource(NetworkLocation location, QString password, RemoteEntry entry,
                    const std::atomic_bool* cancel)
        : location_(std::move(location)), password_(std::move(password)),
          entry_(std::move(entry)), size_(entry_.size), version_(entry_.version),
          cancel_(cancel) {}

    int read(unsigned char* buffer, int size) override {
        if (!buffer || size <= 0) return 0;
        if (cancel_ && cancel_->load()) return -1;
        std::lock_guard<std::mutex> lock(mutex_);
        if (failed_) return -1;
        if (size_ >= 0 && position_ >= size_) return 0;
        const qint64 offset = position_ - blockStart_;
        if (blockStart_ < 0 || offset < 0 || offset >= block_.size()) {
            qint64 want = kBlock;
            if (size_ >= 0) want = std::min<qint64>(want, static_cast<qint64>(size_ - position_));
            if (want <= 0) return 0;
            const RangeRead response = readRemoteRange(location_, password_, entry_.path,
                position_, want, 0, version_);
            if (!response.ok) {
                failed_ = true;
                authRequired_ = response.authRequired;
                error_ = response.error;
                return -1;
            }
            if (version_.isEmpty() && !response.validator.isEmpty()) version_ = response.validator;
            else if (!version_.isEmpty() && !response.validator.isEmpty()
                     && response.validator != version_) {
                failed_ = true;
                error_ = QStringLiteral("This file changed on the server while it was open.");
                return -1;
            }
            if (size_ < 0 && response.total >= 0) size_ = response.total;
            blockStart_ = position_;
            block_ = response.body;
            if (block_.isEmpty()) return 0;
        }
        const qint64 offsetNow = position_ - blockStart_;
        const int got = static_cast<int>(std::min<qint64>(
            size, static_cast<qint64>(block_.size()) - offsetNow));
        if (got <= 0) return 0;
        std::memcpy(buffer, block_.constData() + offsetNow, static_cast<std::size_t>(got));
        position_ += got;
        return got;
    }

    std::int64_t seek(std::int64_t offset, int whence) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (whence == kSeekSize) return size_;
        std::int64_t base = 0;
        if (whence == SEEK_CUR) base = position_;
        else if (whence == SEEK_END) {
            if (size_ < 0) return -1;
            base = size_;
        } else if (whence != SEEK_SET) return -1;
        if ((offset > 0 && base > std::numeric_limits<std::int64_t>::max() - offset)
            || (offset < 0 && offset < -base)) return -1;
        position_ = std::max<std::int64_t>(0, base + offset);
        if (size_ >= 0) position_ = std::min<std::int64_t>(position_, size_);
        return position_;
    }

    std::int64_t size() const override {
        std::lock_guard<std::mutex> lock(mutex_);
        return size_;
    }

    void cancel() override {
        std::lock_guard<std::mutex> lock(mutex_);
        cancelled_ = true;
    }

    bool authRequired() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return authRequired_;
    }
    QString error() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return error_;
    }

private:
    static constexpr qint64 kBlock = 1024 * 1024;
    NetworkLocation location_;
    QString password_;
    RemoteEntry entry_;
    std::int64_t size_{-1};
    QByteArray version_;
    const std::atomic_bool* cancel_{nullptr};
    mutable std::mutex mutex_;
    std::int64_t position_{0};
    qint64 blockStart_{-1};
    QByteArray block_;
    bool failed_{false};
    bool cancelled_{false};
    bool authRequired_{false};
    QString error_;
};

bool imageSuffix(const QString& suffix) {
    static const QStringList names = {
        QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("png"),
        QStringLiteral("webp"), QStringLiteral("bmp"), QStringLiteral("gif"),
        QStringLiteral("heic"), QStringLiteral("heif"), QStringLiteral("tif"),
        QStringLiteral("tiff"),
    };
    return names.contains(suffix);
}
bool videoSuffix(const QString& suffix) {
    static const QStringList names = {
        QStringLiteral("mp4"), QStringLiteral("m4v"), QStringLiteral("mkv"),
        QStringLiteral("avi"), QStringLiteral("mov"), QStringLiteral("wmv"),
        QStringLiteral("webm"), QStringLiteral("ts"), QStringLiteral("mts"),
        QStringLiteral("m2ts"), QStringLiteral("flv"), QStringLiteral("3gp"),
        QStringLiteral("mpg"), QStringLiteral("mpeg"), QStringLiteral("vob"),
        QStringLiteral("asf"),
    };
    return names.contains(suffix);
}
bool audioSuffix(const QString& suffix) {
    static const QStringList names = {
        QStringLiteral("mp3"), QStringLiteral("flac"), QStringLiteral("wav"),
        QStringLiteral("wave"), QStringLiteral("ogg"), QStringLiteral("oga"),
        QStringLiteral("opus"), QStringLiteral("m4a"), QStringLiteral("aac"),
        QStringLiteral("wma"), QStringLiteral("aiff"), QStringLiteral("aif"),
        QStringLiteral("alac"), QStringLiteral("mp2"), QStringLiteral("mka"),
    };
    return names.contains(suffix);
}

QImage scaledProbeImage(const QImage& source, const int maxEdge) {
    if (source.isNull() || maxEdge <= 0) return source;
    if (source.width() <= maxEdge && source.height() <= maxEdge) return source;
    return source.scaled(maxEdge, maxEdge, Qt::KeepAspectRatio, Qt::SmoothTransformation);
}

} // namespace

RemoteProbe probeRemoteEntry(const NetworkLocation& location, const QString& password,
    const RemoteEntry& entry, const int maxEdge, const std::atomic_bool* cancel,
    const bool fullMetadata) {
    RemoteProbe probe;
    if (entry.directory || entry.path.isEmpty()) {
        probe.error = QStringLiteral("Not a file.");
        return probe;
    }
    const QString suffix = QFileInfo(entry.name).suffix().toLower();
    const bool isImage = imageSuffix(suffix);
    const bool isVideo = videoSuffix(suffix);
    const bool isAudio = audioSuffix(suffix);
    const bool isPdf = suffix == QStringLiteral("pdf");

    // A media probe reads just a prefix on DAV, but native packages must be
    // authenticated as a whole. Avoid silently fetching movies during browsing.
    if (localToken(password) && (!isImage || entry.size > 2LL*1024*1024)) {
        probe.rangeSupported=true;
        return probe;
    }

    if (isImage) {
        const qint64 cap = 64LL * 1024 * 1024;
        const qint64 want = entry.size > 0 ? std::min(entry.size, cap) : cap;
        const RangeRead response = readRemoteRange(location, password, entry.path, 0, want, 0, entry.version);
        if (!response.ok) {
            probe.error = response.error;
            probe.authRequired = response.authRequired;
            return probe;
        }
        probe.rangeSupported = response.ranged || location.protocol == QStringLiteral("smb");
        probe.head = response.body.left(560);
        if (entry.size > cap && response.body.size() < entry.size) {
            probe.ok = true;
            probe.error = QStringLiteral("Image is too large for a listing thumbnail.");
            return probe;
        }
        QImage decoded;
        if (!decoded.loadFromData(response.body)) {
            probe.ok = true;
            return probe;
        }
        probe.image = scaledProbeImage(decoded, maxEdge);
        probe.width = decoded.width();
        probe.height = decoded.height();
        probe.ok = true;
        return probe;
    }

    if (isPdf) {
        probe.head = QByteArray("%PDF-");
        probe.ok = true;
        probe.rangeSupported = location.protocol == QStringLiteral("smb")
            || remoteSupportsRanges(location, password, entry, nullptr, nullptr);
        const qint64 cap = 32LL * 1024 * 1024;
        if (entry.size <= 0 || entry.size > cap) return probe;
        const RangeRead response = readRemoteRange(location, password, entry.path, 0, entry.size, 0, entry.version);
        if (!response.ok) {
            probe.error = response.error;
            probe.authRequired = response.authRequired;
            probe.ok = false;
            return probe;
        }
        std::vector<unsigned char> bytes(response.body.begin(), response.body.end());
        const QImage page = renderPdfFirstPage(bytes, std::max(64, maxEdge));
        if (!page.isNull()) {
            probe.image = page;
            probe.width = page.width();
            probe.height = page.height();
        }
        return probe;
    }

    if (isVideo || isAudio) {
        if (cancel && cancel->load()) {
            probe.error = QStringLiteral("Canceled.");
            return probe;
        }
        if (location.protocol != QStringLiteral("smb")) {
            const RangeRead check = readRemoteRange(location, password, entry.path, 0, 1);
            probe.rangeSupported = check.ok && check.ranged;
            if (check.authRequired) {
                probe.authRequired = true;
                probe.error = check.error;
                return probe;
            }
            if (!check.ok) {
                probe.error = check.error;
                return probe;
            }
            if (!check.ranged && entry.size > 4LL * 1024 * 1024) {
                probe.ok = false;
                probe.error = QStringLiteral("This server does not support byte-range requests.");
                return probe;
            }
        } else {
            probe.rangeSupported = true;
        }
        ProbeByteSource source(location, password, entry, cancel);
        MediaDecoder decoder;
        if (isAudio) {
            decoder.prepare_for_audio();
            decoder.set_stream_cache_bytes(256U * 1024U);
        } else {
            decoder.set_stream_cache_bytes(1024U * 1024U);
        }
        QString openError;
        const QByteArray hint = entry.name.toUtf8();
        if (!decoder.open_source(&source, &openError, hint.constData())) {
            probe.error = openError;
            probe.authRequired = source.authRequired();
            probe.ok = false;
            return probe;
        }
        probe.ok = true;
        probe.hasMedia = true;
        probe.durationMs = decoder.duration_ms();
        probe.codec = QString::fromStdString(decoder.video_codec_name());
        if (decoder.has_audio()) {
            const AudioTags tags = decoder.audio_tags();
            probe.title = tags.title;
            probe.artist = tags.artist;
            probe.album = tags.album;
        }
        if (isAudio) {
            const QImage cover = decoder.attached_cover();
            if (!cover.isNull()) {
                probe.image = scaledProbeImage(cover, maxEdge);
                probe.imageIsCover = true;
                probe.width = cover.width();
                probe.height = cover.height();
            }
            decoder.close();
            return probe;
        }
        probe.width = decoder.video_width();
        probe.height = decoder.video_height();
        if (fullMetadata && decoder.has_video()) {
            DecodedFrame frame;
            for (int guard = 0; guard < 600; ++guard) {
                if (cancel && cancel->load()) break;
                const DecodeStep step = decoder.decode_next_video_frame(&frame);
                if (step == DecodeStep::VideoFrame) {
                    if (!frame.image.isNull()) {
                        probe.image = scaledProbeImage(frame.image, maxEdge);
                        if (frame.source_width > 0) probe.width = frame.source_width;
                        if (frame.source_height > 0) probe.height = frame.source_height;
                    }
                    break;
                }
                if (step == DecodeStep::AudioReady) {
                    (void)decoder.take_audio_samples(64U * 1024U);
                    continue;
                }
                break;
            }
        }
        decoder.close();
        return probe;
    }

    // Unknown/text/record: the first bytes let the UI identify the type using
    // the same sniffing as the local library.
    const RangeRead response = readRemoteRange(location, password, entry.path, 0, 560, 0, entry.version);
    if (!response.ok) {
        probe.error = response.error;
        probe.authRequired = response.authRequired;
        return probe;
    }
    probe.head = response.body;
    probe.rangeSupported = response.ranged || location.protocol == QStringLiteral("smb");
    probe.ok = true;
    return probe;
}

// ---------------------------------------------------------------------------
// Dialog
// ---------------------------------------------------------------------------

namespace {
bool confirmNetwork(QWidget* host, const QString& title, const QString& message) {
    InWindowSheet sheet(host->window());
    sheet.setTitle(title);
    sheet.setMessage(message, true);
    auto* no = sheet.addButton(QObject::tr("No"), 0, false);
    sheet.addButton(QObject::tr("Yes"), 1, true);
    sheet.setDefaultAction(no);
    return sheet.run() == 1;
}

void networkError(QWidget* host, const QString& error) {
    InWindowSheet sheet(host->window());
    sheet.setTitle(QObject::tr("Network location"));
    sheet.setMessage(error, true);
    sheet.addButton(QObject::tr("OK"), 1, true);
    sheet.run();
}
} // namespace

NetworkLocationDialog::NetworkLocationDialog(const Mode mode, const NetworkLocation& initial,
    const QString& password, QWidget* parent)
    : InWindowSheet(parent ? parent->window() : qApp->activeWindow()), mode_(mode), initial_(initial) {
    setObjectName(QStringLiteral("networkDialog"));
    setTitle(mode == Mode::Add ? tr("Connect to server")
        : mode == Mode::Edit ? tr("Edit connected vault")
        : QStringLiteral("Sign in"));
    auto* outer = body();
    auto* form = new QFormLayout;
    form->setSpacing(10);
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    address_ = new QLineEdit(initial.address, this);
    address_->setReadOnly(mode == Mode::SignIn);
    address_->setObjectName(QStringLiteral("networkAddress"));
    address_->setAccessibleName(tr("Address"));
    address_->setPlaceholderText(tr("https://server/vault or \\\\server\\share"));
    form->addRow(tr("Address"), address_);
    username_ = new QLineEdit(initial.username, this);
    username_->setObjectName(QStringLiteral("networkUsername"));
    username_->setPlaceholderText(QStringLiteral("User name"));
    username_->setAccessibleName(QStringLiteral("User name"));
    form->addRow(tr("Username"), username_);

    password_ = new QLineEdit(password, this);
    password_->setObjectName(QStringLiteral("networkPassword"));
    password_->setEchoMode(QLineEdit::Password);
    password_->setPlaceholderText(QStringLiteral("Password"));
    password_->setAccessibleName(QStringLiteral("Password"));
    form->addRow(tr("Account password"), password_);
#ifdef Q_OS_WIN
    trustCertificate_ = new QCheckBox(tr("Use a verified self-signed certificate"), this);
    trustCertificate_->setObjectName(QStringLiteral("networkTrustCertificate"));
    form->addRow(trustCertificate_);
    auto updateTrust = [this] {
        const auto raw = address_->text().trimmed();
        trustCertificate_->setVisible(!raw.isEmpty() && !raw.startsWith("\\\\")
            && !raw.startsWith("//") && !raw.startsWith("smb:", Qt::CaseInsensitive)
            && !raw.startsWith("http:", Qt::CaseInsensitive));
        trustCertificate_->setChecked(initial_.allowSelfSigned && raw == initial_.address);
    };
    connect(address_, &QLineEdit::textChanged, this, updateTrust);
    updateTrust();
#endif
    auto* hint = new QLabel(tr("Choose a vault after signing in. Each managed vault asks for its own password."), this);
    hint->setWordWrap(true);
    form->addRow(hint);

    outer->addLayout(form);

    error_ = new QLabel(this);
    error_->setObjectName(QStringLiteral("networkError"));
    error_->setWordWrap(true);
    error_->setStyleSheet(QStringLiteral("QLabel#networkError { color: palette(text); font-weight:600; background:transparent; }"));
    error_->hide();
    outer->addWidget(error_);

    auto* cancel = addButton(tr("Cancel"), 0, false);
    cancel->setObjectName(QStringLiteral("networkCancel"));
    auto* connectButton = new QPushButton(mode == Mode::Add ? tr("Connect")
        : mode == Mode::Edit ? tr("Save") : tr("Sign in"));
    connectButton->setObjectName(QStringLiteral("networkConnect"));
    connectButton->setProperty("sheetPrimary", true);
    addButtonWidget(connectButton);
    setDefaultAction(connectButton);
    connect(connectButton, &QPushButton::clicked, this, [this] { accept(); });
    connect(address_, &QLineEdit::returnPressed, this, [this] { username_->setFocus(); });
    connect(password_, &QLineEdit::returnPressed, this, [this] { accept(); });
    connect(username_, &QLineEdit::returnPressed, password_, [this] { password_->setFocus(); });
    QTimer::singleShot(0, this, [this] {
        if (mode_ == Mode::SignIn && !username_->text().isEmpty()) password_->setFocus();
        else address_->setFocus();
    });
}

NetworkLocation NetworkLocationDialog::location() const {
    return result_;
}

QString NetworkLocationDialog::password() const {
    return passwordValue_;
}

void NetworkLocationDialog::accept() {
    if (error_ != nullptr) error_->hide();
    auto fail = [this](const QString& message) {
        if (error_ != nullptr) {
            error_->setText(message);
            error_->setVisible(true);
        }
        return;
    };
    QString raw = address_->text().trimmed();
    const bool smb = raw.startsWith("\\\\") || raw.startsWith("//")
        || raw.startsWith("smb://", Qt::CaseInsensitive);
    if (raw.startsWith("smb://", Qt::CaseInsensitive)) raw.remove(0, 6);
#ifndef Q_OS_WIN
    if (smb) {
        fail(tr("Shared folders are available on Windows only."));
        return;
    }
#endif
    if (!smb && !raw.isEmpty() && !raw.contains("://")) raw.prepend("https://");
    QString error;
    const auto address = smb ? normalizeSmbAddress(raw, {}, &error)
                             : normalizeWebDavAddress(raw, {}, &error);
    if (address.isEmpty()) {
        fail(error.isEmpty() ? QStringLiteral("Enter a server address.") : error);
        return;
    }
    result_ = NetworkLocation();
    result_.id = initial_.id.isEmpty()
        ? QUuid::createUuid().toString(QUuid::WithoutBraces) : initial_.id;
    result_.protocol = smb ? QStringLiteral("smb") : QStringLiteral("webdav");
    result_.address = address;
    result_.username = username_->text().trimmed();
    const bool sameServer = address == initial_.address && result_.protocol == initial_.protocol;
    result_.remember = sameServer && initial_.remember;
    result_.allowSelfSigned = sameServer && initial_.allowSelfSigned;
#ifdef Q_OS_WIN
    const QUrl endpoint(address);
    result_.allowSelfSigned = !smb && endpoint.scheme() == "https" && trustCertificate_->isChecked();
    if (result_.allowSelfSigned) {
        const auto setting = certificateSetting(endpoint);
        QSettings settings;
        const auto expected = settings.value(setting).toByteArray();
        WinHttpHandle session, connection, request;
        if (!winHttpOpenRequest(endpoint, "HEAD", {}, {}, false, &session, &connection, &request, &error)) {
            fail(error);
            return;
        }
        const auto fingerprint = serverFingerprint(connection.value);
        if (fingerprint.isEmpty()) {
            fail(tr("Could not read the server certificate. Check the address and connection."));
            return;
        }
        if (!expected.isEmpty() && fingerprint != expected) {
            fail(tr("The saved certificate has changed. Verify the new certificate with the administrator."));
            return;
        }
        if (expected.isEmpty()) {
            const auto display = QByteArray::fromHex(fingerprint).toHex(':').toUpper();
            if (!confirmNetwork(this, tr("Verify server certificate"),
                tr("Check this SHA-256 fingerprint with the administrator of %1 before trusting it on this PC.\n\n%2")
                    .arg(endpoint.authority(),QString::fromLatin1(display)))) return;
            settings.setValue(setting, QString::fromLatin1(fingerprint));
        }
    }
#endif
    if (sameServer) result_.name = initial_.name;
    if (result_.name.isEmpty()) result_.name = defaultLocationName(result_);
    passwordValue_ = password_->text();
    finish(1);
}

// ---------------------------------------------------------------------------
// Left-pane Network panel
// ---------------------------------------------------------------------------

namespace {
constexpr int VaultRole = Qt::UserRole + 4;
constexpr int UnlockedRole = Qt::UserRole + 5;
constexpr int ExpandedRole = Qt::UserRole + 6;

class VaultList final : public QListWidget {
public:
    using QListWidget::QListWidget;

    bool lockClick{false};

    void mouseReleaseEvent(QMouseEvent* event) override {
        auto* item = itemAt(event->pos());
        if (item && event->button() == Qt::LeftButton && item->data(UnlockedRole).toBool()) {
            const int x = event->pos().x() - visualItemRect(item).left();
            lockClick = x >= 23 && x <= 45;
        }
        QListWidget::mouseReleaseEvent(event);
        lockClick = false;
    }
};

class ShareDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        if (index.data(VaultRole).isValid() || index.data(ExpandedRole).isValid()) {
            QStyleOptionViewItem row(option);
            initStyleOption(&row, index);
            const auto title = row.text;
            row.text.clear();
            row.icon = {};
            const auto* style = row.widget ? row.widget->style() : QApplication::style();
            style->drawControl(QStyle::CE_ItemViewItem, &row, p, row.widget);
            p->save();
            p->setRenderHint(QPainter::Antialiasing);
            const bool child = index.data(VaultRole).isValid();
            const auto bounds = row.rect;
            const int mid = bounds.center().y();
            const int left = bounds.left() + (child ? 26 : 20);
            const auto color = row.palette.color(QPalette::Text);
            if (child) {
                p->setPen(QColor(144,144,155,75));
                p->drawLine(bounds.left()+12, bounds.top(), bounds.left()+12, bounds.bottom());
                p->drawLine(bounds.left()+12, mid, left-4, mid);
            } else {
                p->setPen(QPen(color, 1.4, Qt::SolidLine, Qt::RoundCap));
                const int x = bounds.left()+9;
                if (index.data(ExpandedRole).toBool()) {
                    p->drawLine(x-3, mid-2, x, mid+1);
                    p->drawLine(x, mid+1, x+3, mid-2);
                } else {
                    p->drawLine(x-1, mid-3, x+2, mid);
                    p->drawLine(x+2, mid, x-1, mid+3);
                }
            }
            const auto icon = qvariant_cast<QIcon>(index.data(Qt::DecorationRole));
            if (child && index.data(UnlockedRole).toBool()) {
                QPixmap openLock = icon.pixmap(16, 16);
                QPainter tint(&openLock);
                tint.setCompositionMode(QPainter::CompositionMode_SourceIn);
                tint.fillRect(openLock.rect(), row.palette.color(QPalette::Base).lightness() < 128
                    ? QColor("#67dec0") : QColor("#007861"));
                tint.end();
                p->drawPixmap(QRect(left, mid-8, 16, 16), openLock);
            } else {
                icon.paint(p, QRect(left, mid-8, 16, 16));
            }
            const auto textRect = bounds.adjusted(left - bounds.left()+23, 0, -6, 0);
            auto font = row.font;
            if (!child) font.setWeight(QFont::DemiBold);
            p->setFont(font);
            p->setPen(color);
            p->drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter,
                        p->fontMetrics().elidedText(title, Qt::ElideRight, textRect.width()));
            p->restore();
            return;
        }
        const auto free = index.data(Qt::UserRole + 1).toString();
        if (free.isEmpty()) return QStyledItemDelegate::paint(p, option, index);
        QStyleOptionViewItem row(option);
        initStyleOption(&row, index);
        const auto name = row.text;
        row.text.clear();
        const auto* style = row.widget ? row.widget->style() : QApplication::style();
        style->drawControl(QStyle::CE_ItemViewItem, &row, p, row.widget);
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const auto area = row.rect.adjusted(30, 0, -9, -5);
        auto font = row.font;
        font.setPixelSize(12);
        p->setFont(font);
        auto ink = row.palette.color(QPalette::Text);
        ink.setAlpha(170);
        p->setPen(ink);
        const int right = p->fontMetrics().horizontalAdvance(free);
        p->drawText(area, Qt::AlignVCenter | Qt::AlignRight, free);
        p->setFont(row.font);
        p->setPen(row.palette.color(QPalette::Text));
        const auto label = area.adjusted(0, 0, -right - 8, 0);
        p->drawText(label, Qt::AlignLeft | Qt::AlignVCenter,
            p->fontMetrics().elidedText(name, Qt::ElideMiddle, qMax(0, label.width())));
        const auto used = index.data(Qt::UserRole + 2).toDouble();
        const QRectF bar(area.left(), area.bottom() - 2, area.width(), 2);
        p->setPen(Qt::NoPen);
        ink.setAlpha(40);
        p->setBrush(ink);
        p->drawRoundedRect(bar, 1, 1);
        p->setBrush(used > .9 ? QColor("#ed5656") : row.palette.color(QPalette::Highlight));
        p->drawRoundedRect(QRectF(bar.x(), bar.y(), bar.width() * used, 2), 1, 1);
        p->restore();
    }
};
}

void NetworkPanel::setSpace(const QString& id, qint64 used, qint64 available) {
    for (int i = 0; i < list_->count(); ++i) {
        auto* item = list_->item(i);
        if (item->data(Qt::UserRole).toString() != id) continue;
        const double total = double(used) + available;
        if (used < 0 || available < 0 || total <= 0) return;
        item->setData(Qt::UserRole + 1, tr("%1 free").arg(
            QLocale().formattedDataSize(available, 1, QLocale::DataSizeSIFormat)));
        item->setData(Qt::UserRole + 2, double(used) / total);
        item->setToolTip(item->data(Qt::UserRole + 3).toString() + "\n" +
            tr("%1 free of %2").arg(QLocale().formattedDataSize(available, 2, QLocale::DataSizeSIFormat),
                                    QLocale().formattedDataSize(qint64(total), 2, QLocale::DataSizeSIFormat)));
    }
}

NetworkPanel::NetworkPanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("networkPanel"));
    setStyleSheet(QStringLiteral(
        "QWidget#networkPanel { background: transparent; }"
        "QLabel#networkPaneTitle { color: palette(text); font: 600 12px 'Segoe UI'; background: transparent; }"
        "QLabel#networkEmpty { color: palette(placeholder-text); font: 11px 'Segoe UI'; background: transparent; }"
        "QListWidget#networkList { background: transparent; border: none; color: palette(text); outline: none; }"
        "QListWidget#networkList::item { min-height: 28px; padding: 2px 4px; border-radius: 6px; }"
        "QListWidget#networkList::item:hover { background: rgba(140, 140, 150, 30); }"
        "QListWidget#networkList::item:selected { background: rgba(38, 114, 200, 90); color: palette(text); }"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 4, 0, 2);
    layout->setSpacing(2);

    auto* header = new QHBoxLayout;
    header->setContentsMargins(6, 0, 2, 0);
    header->setSpacing(4);
    auto* icon = new QLabel(this);
    icon->setAttribute(Qt::WA_TransparentForMouseEvents);
    header->addWidget(icon);
    auto* title = new QLabel(QStringLiteral("Network"), this);
    title->setObjectName(QStringLiteral("networkPaneTitle"));
    header->addWidget(title);
    header->addStretch(1);
    auto* add = new QToolButton(this);
    add->setObjectName(QStringLiteral("addNetworkLocation"));
    add->setToolTip(QStringLiteral("Add network location…"));
    add->setAccessibleName(tr("Connect vault"));
    auto tintControls = [this, icon, add] {
        auto ink = palette().color(QPalette::WindowText);
        icon->setPixmap(icons::lucideSolid(QStringLiteral("wifi"), ink).pixmap(15, 15));
        add->setIcon(icons::lucideSolid(QStringLiteral("plus"), ink));
    };
    tintControls();
    connect(qApp, &QApplication::paletteChanged, this, [this, tintControls] {
        QTimer::singleShot(0, this, tintControls);
    });
    add->setIconSize(QSize(14, 14));
    add->setFixedSize(22, 22);
    add->setCursor(Qt::PointingHandCursor);
    add->setFocusPolicy(Qt::StrongFocus);
    add->setStyleSheet(QStringLiteral(
        "QToolButton { background: transparent; border: none; border-radius: 6px; padding: 0; }"
        "QToolButton:hover { background: rgba(140, 140, 150, 35); }"
        "QToolButton:focus { border: 1px solid palette(highlight); }"));
    header->addWidget(add, 0, Qt::AlignRight);
    layout->addLayout(header);

    empty_ = new QLabel(QStringLiteral("No network locations"), this);
    empty_->setObjectName(QStringLiteral("networkEmpty"));
    empty_->setContentsMargins(6, 0, 6, 2);
    layout->addWidget(empty_);

    list_ = new VaultList(this);
    list_->setObjectName(QStringLiteral("networkList"));
    list_->setItemDelegate(new ShareDelegate(list_));
    list_->setAcceptDrops(true);
    list_->viewport()->setAcceptDrops(true);
    list_->setDragDropMode(QAbstractItemView::DropOnly);
    list_->setDropIndicatorShown(false);
    list_->setAccessibleName(QStringLiteral("Network locations"));
    list_->setFrameShape(QFrame::NoFrame);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    list_->setUniformItemSizes(true);
    list_->setIconSize(QSize(16, 16));
    list_->setSelectionMode(QAbstractItemView::SingleSelection);
    list_->setContextMenuPolicy(Qt::CustomContextMenu);
    list_->setTextElideMode(Qt::ElideMiddle);
    list_->setFrameShape(QFrame::NoFrame);
    layout->addWidget(list_);

    connect(add, &QToolButton::clicked, this, [this] { addLocation(); });
    const auto activate = [this](QListWidgetItem* item) {
        if (item == nullptr) return;
        const QString id = item->data(Qt::UserRole).toString();
        const auto key = item->data(VaultRole).toString();
        if (item->data(VaultRole).isValid() && key.isEmpty()) {
            for (const auto& location : loadNetworkLocations()) {
                if (location.id == id) { emit createVaultRequested(location); return; }
            }
            return;
        }
        if (!key.isEmpty()) {
            if (static_cast<VaultList*>(list_)->lockClick) {
                emit lockRequested(id, key);
                return;
            }
            emit vaultChosen(id, key);
            return;
        }
        if (servers_.contains(id)) {
            servers_[id].collapsed = !servers_[id].collapsed;
            reload();
            return;
        }
        for (const auto& location : loadNetworkLocations()) {
            if (location.id == id) {
                emit locationChosen(location);
                return;
            }
        }
    };
    connect(list_, &QListWidget::itemClicked, this, activate);
    auto* enter = new QShortcut(QKeySequence(Qt::Key_Return), list_);
    enter->setContext(Qt::WidgetShortcut);
    connect(enter, &QShortcut::activated, this, [this] {
        auto* item = list_->currentItem();
        if (!item) return;
        const auto key = item->data(VaultRole).toString();
        if (key.isEmpty()) emit list_->itemClicked(item);
        else emit vaultChosen(item->data(Qt::UserRole).toString(), key);
    });
    connect(list_, &QWidget::customContextMenuRequested, this, [this](const QPoint& position) {
        showContextMenu(position);
    });
    reload();
}

void NetworkPanel::setVaults(const QString& server, const QMap<QString, QString>& names,
        const QSet<QString>& unlocked, bool owner) {
    auto& rows = servers_[server];
    if (rows.names == names && rows.unlocked == unlocked && rows.owner == owner && !rows.collapsed) return;
    rows = {names, unlocked, owner, false};
    reload();
}

void NetworkPanel::clearVaults() {
    servers_.clear();
    reload();
}

void NetworkPanel::selectVault(const QString& server, const QString& key) {
    for (int i = 0; i < list_->count(); ++i) {
        auto* item = list_->item(i);
        if (item->data(Qt::UserRole).toString() == server && item->data(VaultRole).toString() == key) {
            list_->setCurrentItem(item);
            return;
        }
    }
}

void NetworkPanel::reload() {
    if (list_ == nullptr) return;
    const auto* selected = list_->currentItem();
    const auto selectedId = selected && selected->isSelected() ? selected->data(Qt::UserRole).toString() : QString();
    const auto selectedKey = selected ? selected->data(VaultRole).toString() : QString();
    list_->clear();
    const auto locations = loadNetworkLocations();
    for (const auto& location : locations) {
        auto* item = new QListWidgetItem(
            QIcon(location.protocol == QStringLiteral("smb")
                ? QStringLiteral(":/arke/folder.png") : QStringLiteral(":/arke/place-cloud.png")),
            location.name, list_);
        item->setData(Qt::UserRole, location.id);
        QString tip = protocolLabel(location.protocol) + QStringLiteral("\n") + location.address;
        if (!location.username.isEmpty()) tip += QStringLiteral("\n") + location.username;
        item->setData(Qt::UserRole + 3, tip);
        item->setToolTip(tip);
        if (!servers_.contains(location.id)) continue;
        const auto& group = servers_[location.id];
        item->setData(ExpandedRole, !group.collapsed);
        if (group.collapsed) continue;
        auto keys = group.names.keys();
        std::sort(keys.begin(), keys.end(), [&](const QString& left, const QString& right) {
            return QString::localeAwareCompare(group.names.value(left), group.names.value(right)) < 0;
        });
        for (const auto& key : keys) {
            const bool open = group.unlocked.contains(key);
            const auto name = group.names.value(key);
            const auto state = open ? tr("Unlocked") : tr("Locked");
            auto* child = new QListWidgetItem(QIcon(open ? ":/icons/lucide/lock-open-20.png"
                                                       : ":/icons/lucide/lock-20.png"), name, list_);
            child->setData(Qt::UserRole, location.id);
            child->setData(VaultRole, key);
            child->setData(UnlockedRole, open);
            child->setData(Qt::AccessibleTextRole, name + " · " + state);
            child->setToolTip(name + " · " + state + (open ? tr("\nClick the open padlock to lock this vault") : tr("\nClick to unlock")));
            child->setFlags(child->flags() | Qt::ItemIsDropEnabled);
        }
        if (group.owner) {
            auto* create = new QListWidgetItem(QIcon(":/icons/lucide/folder-plus-20.png"), tr("New vault…"), list_);
            create->setData(Qt::UserRole, location.id);
            create->setData(VaultRole, QStringLiteral(""));
            create->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
        }
    }
    if (!selectedId.isEmpty()) selectVault(selectedId, selectedKey);
    else list_->setCurrentRow(-1);
    const bool empty = locations.isEmpty();
    empty_->setVisible(empty);
    list_->setVisible(!empty);
    const int rows = std::min(8, list_->count());
    list_->setFixedHeight(empty ? 0 : rows * 32 + 4);
}

void NetworkPanel::addLocation() {
    NetworkLocationDialog dialog(NetworkLocationDialog::Mode::Add, NetworkLocation{}, {}, this);
    if (!dialog.run()) return;
    const auto location = dialog.location();
    auto locations = loadNetworkLocations();
    locations.append(location);
    QString error;
    if (!saveNetworkLocations(locations, &error)) {
        networkError(this, error);
        return;
    }
    setNetworkSessionPassword(location.id, dialog.password());
    reload();
    emit locationsChanged();
    emit locationChosen(location);
}

void NetworkPanel::editLocation(const NetworkLocation& location) {
    QString existingPassword;
    lookupNetworkPassword(location, &existingPassword);
    NetworkLocationDialog dialog(NetworkLocationDialog::Mode::Edit, location, existingPassword, this);
    if (!dialog.run()) return;
    const auto edited = dialog.location();
    auto locations = loadNetworkLocations();
    bool found = false;
    for (auto& entry : locations) {
        if (entry.id == edited.id) {
            entry = edited;
            found = true;
            break;
        }
    }
    if (!found) locations.append(edited);
    QString error;
    if (!saveNetworkLocations(locations, &error)) {
        networkError(this, error);
        return;
    }
    if (edited.address != location.address || edited.username != location.username)
        forgetNetworkCredential(location.id);
    setNetworkSessionPassword(edited.id, dialog.password());
    reload();
    emit locationsChanged();
}

void NetworkPanel::removeLocation(const NetworkLocation& location) {
    const bool answer = confirmNetwork(this, QStringLiteral("Remove network location"),
        QStringLiteral("Remove \"%1\" from the list? Saved credentials for it are forgotten.")
            .arg(location.name));
    if (!answer) return;
    auto locations = loadNetworkLocations();
    for (int i = locations.size() - 1; i >= 0; --i) {
        if (locations.at(i).id == location.id) locations.removeAt(i);
    }
    QString error;
    if (!saveNetworkLocations(locations, &error)) {
        networkError(this, error);
        return;
    }
    forgetNetworkCredential(location.id);
    reload();
    emit locationsChanged();
}

void NetworkPanel::showContextMenu(const QPoint& position) {
    auto* item = list_ != nullptr ? list_->itemAt(position) : nullptr;
    if (item == nullptr) return;
    const QString id = item->data(Qt::UserRole).toString();
    NetworkLocation location;
    bool found = false;
    for (const auto& entry : loadNetworkLocations()) {
        if (entry.id == id) {
            location = entry;
            found = true;
            break;
        }
    }
    if (!found) return;
    QMenu menu(this);
    const auto key = item->data(VaultRole).toString();
    if (!key.isEmpty()) {
        const bool unlocked = item->data(UnlockedRole).toBool();
        auto* open = menu.addAction(unlocked ? tr("Open vault") : tr("Unlock vault…"));
        auto* lock = unlocked ? menu.addAction(tr("Lock vault")) : nullptr;
        const auto* choice = menu.exec(list_->mapToGlobal(position));
        if (choice == open) emit vaultChosen(id, key);
        else if (lock && choice == lock) emit lockRequested(id, key);
        return;
    }
    if (servers_.contains(id)) {
        auto* refresh = menu.addAction(tr("Refresh vaults"));
        connect(refresh, &QAction::triggered, this, [this, location] { emit locationChosen(location); });
        if (servers_.value(id).owner) {
            auto* create = menu.addAction(tr("New vault…"));
            connect(create, &QAction::triggered, this, [this, location] { emit createVaultRequested(location); });
            auto* manage = menu.addAction(tr("Manage vaults…"));
            connect(manage, &QAction::triggered, this, [location] {
                QUrl url(location.address);
                url.setUserInfo({});
                url.setPath("/.mvp-private/manage");
                url.setQuery(QString());
                url.setFragment({});
                QDesktopServices::openUrl(url);
            });
        }
        menu.addSeparator();
    }
    QAction* edit = menu.addAction(QStringLiteral("Edit…"));
    QAction* remove = menu.addAction(QStringLiteral("Remove"));
    QAction* chosen = menu.exec(list_->mapToGlobal(position));
    if (chosen == edit) editLocation(location);
    else if (chosen == remove) removeLocation(location);
}

// ---------------------------------------------------------------------------
// Remote directory browser
// ---------------------------------------------------------------------------

NetworkBrowser::NetworkBrowser(QWidget* parent) : QObject(parent) {}

void NetworkBrowser::clear() {
    ++listGeneration_;
    canManage_ = false;
    thumbnails_ = false;
    used_ = available_ = -1;
    location_ = {};
    password_.clear();
    entries_.clear();
    error_.clear();
    transferDestination_.clear();
    transferName_.clear();
    transferring_ = listing_ = false;
}

void NetworkBrowser::setLocation(const NetworkLocation& location, const QString& password,
                                 const QString& path) {
    clear();
    location_ = location;
    password_ = password;
    listing_ = true;
    const int generation = listGeneration_;
    auto* watcher = new QFutureWatcher<RemoteListing>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, generation, path] {
        const RemoteListing result = watcher->result();
        watcher->deleteLater();
        if (generation != listGeneration_) return;
        listing_ = false;
        if (!result.unverifiedCertificate.isEmpty()) {
            const QUrl server(location_.address);
            const auto fingerprint = result.unverifiedCertificate.toHex(':').toUpper();
            const bool answer = confirmNetwork(qobject_cast<QWidget*>(parent()), tr("Unverified site"),
                tr("This site is unverified. Do you want to continue?\n\n"
                   "Server: %1\nSHA-256: %2\n\n"
                   "Choose Yes only if the fingerprint matches your server. "
                   "This trusts the certificate until you close the app.")
                    .arg(server.host() + ':' + QString::number(server.port(443)), QString::fromLatin1(fingerprint)));
            if (generation != listGeneration_) return;
            if (answer) {
                WebDavTrust::session().accept(server, result.unverifiedCertificate);
                const auto retryLocation = location_;
                const auto retryPassword = password_;
                setLocation(retryLocation, retryPassword, path);
                return;
            }
            error_ = tr("Connection canceled. The server certificate was not verified.");
            emit listingChanged();
            return;
        }
        if (result.vaultManager && result.error.isEmpty()) {
            setProperty("firstVault",result.firstVault);
            setProperty("encryptedKeys", QStringList(result.encryptedKeys.values()));
            canManage_ = result.canManage;
            emit connected();
            if (generation == listGeneration_) emit vaultsAvailable(result.vaultNames);
            return;
        }
        canManage_ = result.canManage;
        thumbnails_ = result.thumbnails;
        used_ = result.used;
        available_ = result.available;
        entries_ = result.entries;
        error_ = result.error;
        emit listingChanged();
        if (generation != listGeneration_) return;
        if (result.authRequired) emit signInRequested();
        else if (result.error.isEmpty()) emit connected();
    });
    watcher->setFuture(QtConcurrent::run([location, password, path] {
        return listRemoteDirectory(location, path, password);
    }));
}

QByteArray NetworkBrowser::serverVersion(const QString& path) const {
    for (const auto& entry : entries_)
        if (entry.path == path) return entry.version;
    return {};
}

namespace {
bool validTransferName(const QString& name) {
    return !name.isEmpty() && name != "." && name != ".." && !name.contains('/')
        && !name.contains('\\') && !name.contains(':') && !name.contains(QChar::Null)
        && !name.endsWith('.') && !name.endsWith(' ');
}

// Read authenticated ranges on demand. A vault copy never needs a plaintext
// export on the local filesystem or file URLs on the Windows clipboard.
class VaultUploadDevice final : public QIODevice {
public:
    VaultUploadDevice(core::Vault& vault, qint64 id, qint64 length, const std::atomic_bool& stop)
        : vault_(vault), id_(id), length_(length), stop_(stop) {
        open(QIODevice::ReadOnly | QIODevice::Unbuffered);
    }
    qint64 size() const override { return length_; }

private:
    qint64 readData(char* data, qint64 requested) override {
        if (stop_.load()) return -1;
        const auto count = qMin<qint64>(qMin<qint64>(requested, length_ - pos()), 1024 * 1024);
        if (count <= 0) return 0;
        auto chunk = vault_.read_video_range(id_, pos(), count);
        if (!chunk || chunk.value().empty()) return -1;
        std::memcpy(data, chunk.value().data(), chunk.value().size());
        return static_cast<qint64>(chunk.value().size());
    }
    qint64 writeData(const char*, qint64) override { return -1; }
    core::Vault& vault_;
    qint64 id_, length_;
    const std::atomic_bool& stop_;
};

RemoteTransfer createRemote(const NetworkLocation& location, const QString& password,
                            const QString& path, const QString& source, QIODevice* stream = nullptr,
                            bool trash = false, const QByteArray& expected = {}, QByteArray* revision = nullptr,
                            const TransferControl* control = nullptr,
                            const std::function<void(qint64)>& onSent = {}, QByteArray* receipt = nullptr) {
    if (receipt) receipt->clear();
    if (control != nullptr && !control->waitIfPaused()) return {false, false, QObject::tr("Canceled.")};
    if (localToken(password))
        return nativePut(password,path,source,stream,trash,expected,revision,control,onSent);
    if (trash && location.protocol != "webdav") return {false, false, QObject::tr("Trash is unavailable.")};
    const bool directory = source.isEmpty() && !stream && !trash;
    if (location.protocol == "smb") {
        const auto target = QDir(QDir::fromNativeSeparators(location.address)).filePath(path);
        if (trash) return {false, false, QObject::tr("Trash is unavailable.")};
        if (directory) {
            if (QDir().mkdir(target)) return {true};
            return {false, false, QObject::tr("Cannot create %1. Check permissions and existing names.").arg(path)};
        }
        QFile local(source);
        QIODevice* input = stream;
        if (input == nullptr) {
            if (!local.open(QIODevice::ReadOnly)) return {false, false, local.errorString()};
            input = &local;
        }
        QTemporaryFile output(target + ".XXXXXX");
        if (!output.open()) return {false, false, output.errorString()};
        qint64 totalSent = 0;
        for (;;) {
            if (control != nullptr && !control->waitIfPaused())
                return {false, false, QObject::tr("Canceled.")};
            const auto bytes = input->read(256 * 1024);
            if (bytes.isEmpty()) break;
            if (output.write(bytes) != bytes.size())
                return {false, false, QObject::tr("Copy failed for %1.").arg(path)};
            totalSent += bytes.size();
            if (onSent) onSent(totalSent);
        }
        if (output.flush() && output.rename(target)) {
            output.setAutoRemove(false);
            return {true};
        }
        const QString writeError = output.errorString();
        return {false, false, writeError.isEmpty()
            ? QObject::tr("Cannot create %1. Check permissions and existing names.").arg(path)
            : writeError};
    }
    QFile local(source);
    QIODevice& file = stream ? *stream : static_cast<QIODevice&>(local);
    if (!trash && !directory && !stream && !file.open(QIODevice::ReadOnly)) return {false, false, file.errorString()};
    const auto url = webDavUrl(location.address, path, directory);
    const auto auth = basicAuthHeader(location.username, password);
    const QByteArray verb = trash ? "MVPTRASH" : directory ? "MKCOL" : "PUT";
    const qint64 length = (trash || directory) ? 0 : file.size();
#ifdef Q_OS_WIN
    WinHttpHandle session, connection, request;
    QString error;
    if (!winHttpOpenRequest(url, QString::fromLatin1(verb), location.username, password,
            location.allowSelfSigned, &session, &connection, &request, &error))
        return {false, false, error};
    DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!WinHttpSetOption(request.value, WINHTTP_OPTION_REDIRECT_POLICY, &redirects, sizeof(redirects)))
        return {false, false, winHttpErrorText(GetLastError())};
    QByteArray headers = "Content-Length: " + QByteArray::number(length) + "\r\n";
    if (!expected.isEmpty()) headers += "If-Match: " + expected + "\r\n";
    else if (!trash) headers += "If-None-Match: *\r\n";
    if (!auth.isEmpty()) headers += "Authorization: " + auth + "\r\n";
    const auto wide = QString::fromLatin1(headers).toStdWString();
    const DWORD total = length >= MAXDWORD ? WINHTTP_IGNORE_REQUEST_TOTAL_LENGTH : static_cast<DWORD>(length);
    if (!WinHttpSendRequest(request.value, wide.c_str(), -1L, nullptr, 0, total, 0))
        return {false, false, winHttpErrorText(GetLastError())};
    qint64 remaining = length;
    qint64 sent = 0;
    while (remaining > 0) {
        if (control != nullptr && !control->waitIfPaused())
            return {false, false, QObject::tr("Canceled.")};
        const auto chunk = file.read(qMin<qint64>(remaining, 256 * 1024));
        if (chunk.isEmpty()) return {false, false, QObject::tr("Could not read the entire file.")};
        DWORD written = 0;
        if (!WinHttpWriteData(request.value, chunk.constData(), chunk.size(), &written) || written != chunk.size())
            return {false, false, winHttpErrorText(GetLastError())};
        remaining -= written;
        sent += written;
        if (onSent) onSent(sent);
    }
    DWORD status = 0, size = sizeof(status);
    if (!WinHttpReceiveResponse(request.value, nullptr)
        || !WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX))
        return {false, false, winHttpErrorText(GetLastError())};
#else
    QNetworkAccessManager manager;
    configureNetworkProxy(&manager);
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setHeader(QNetworkRequest::ContentLengthHeader, length);
    if (!expected.isEmpty()) request.setRawHeader("If-Match", expected);
    else if (!trash) request.setRawHeader("If-None-Match", "*");
    if (!auth.isEmpty()) request.setRawHeader("Authorization", auth);
    auto* reply = manager.sendCustomRequest(request, verb, (trash || directory) ? nullptr : &file);
    QObject::connect(reply, &QNetworkReply::sslErrors, reply,
        [reply](const QList<QSslError>& errors) {
            WebDavTrust::session().check(reply, errors);
        });
    QEventLoop loop;
    bool canceled = false;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(reply, &QNetworkReply::uploadProgress, &loop, [&](qint64 sent, qint64) {
        if (control != nullptr && control->canceled()) {
            canceled = true;
            reply->abort();
            return;
        }
        if (onSent) onSent(sent);
    });
    loop.exec();
    if (canceled) return {false, false, QObject::tr("Canceled.")};
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (receipt) *receipt = reply->rawHeader("Vault-SHA256");
    if (revision) *revision = reply->rawHeader("ETag");
    if (!status) return {false, false, reply->errorString()};
#endif
#ifdef Q_OS_WIN
    if (receipt) {
        wchar_t digest[65]{};
        DWORD length = sizeof(digest);
        if (WinHttpQueryHeaders(request.value, WINHTTP_QUERY_CUSTOM, L"Vault-SHA256",
                                digest, &length, WINHTTP_NO_HEADER_INDEX))
            *receipt = QString::fromWCharArray(digest, int(length / sizeof(wchar_t))).toLatin1();
    }
    if (revision) *revision = responseVersion(request.value);
#endif
    if (status == 412 && !expected.isEmpty())
        return {false, false, QObject::tr("The server file changed. Your edits were not uploaded. Copy them before reopening the file.")};
    if (trash) {
        if (status == 204) return {true};
        return {false, status == 401, QObject::tr("Cannot move %1 to Trash. Check access and wait for uploads to finish (HTTP %2).").arg(path).arg(status)};
    }
    if (status == 200 || status == 201 || status == 204) return {true};
    if (status == 507) return {false, false, QObject::tr("Not enough storage on the server for %1.").arg(path)};
    if (status == 412) return {false, false, QObject::tr("Already exists: %1").arg(path)};
    if (status == 403 || status == 405)
        return {false, false, QObject::tr("Cannot create %1. Check write access or an existing folder. For Mega Vault Server enable --writable.").arg(path)};
    return {false, status == 401, QObject::tr("Could not upload %1 (HTTP %2).").arg(path).arg(status)};
}
} // namespace

namespace {
int webDavVerb(const NetworkLocation&,const QString&,const QString&,const QString&,const QString&,QString*);
}
#include "native_cloud.inc"

RemoteListing createNativeCloud(const NetworkLocation& location,const QString& account,
                                const QString& name,const QByteArray& password,bool first) {
    RemoteListing result;
    QByteArray box, secret;
    if (!vaultEnvelope(password,box,secret,true)) {
        result.error=QObject::tr("Cannot protect the new vault key.");
        return result;
    }
    secret.fill(0);
    const auto id=first ? QStringLiteral("library") : QUuid::createUuid().toString(QUuid::Id128);
    QString headers="Vault-Name: " + QString::fromLatin1(name.toUtf8().toBase64()) + "\r\n"
        + "Vault-Keybox: " + QString::fromLatin1(box) + "\r\n";
    if (!first) headers+="Vault-Id: "+id+"\r\n";
    const int status=webDavVerb(location,account,"MVPCREATE",".mvp-private/manage",headers,&result.error);
    if (status!=201) {
        if (status==409) result.error=QObject::tr("Check the vault name and refresh the server. Names must be unique, including archived vaults.");
        else if (result.error.isEmpty()) result.error=QObject::tr("Cannot create a vault. Check administrator access and the server version (HTTP %1).").arg(status);
        return result;
    }
    result=openNativeCloud(location,account,id,password);
    result.vaultNames.insert(id,name);
    return result;
}

namespace {
class CloudSink final : public QIODevice {
public:
    CloudSink(core::StreamImport& stream, const std::atomic_bool& stop) : stream_(stream), stop_(stop) {
        open(WriteOnly | Unbuffered);
    }
    bool isSequential() const override { return true; }
private:
    qint64 readData(char*, qint64) override { return -1; }
    qint64 writeData(const char* data, qint64 length) override {
        if (stop_.load()) return -1;
        return stream_.append({reinterpret_cast<const unsigned char*>(data), size_t(length)}) ? length : -1;
    }
    core::StreamImport& stream_;
    const std::atomic_bool& stop_;
};
}

QString CloudDocument::load(const std::atomic_bool& canceled, const QByteArray* initial) {
    if (entry.path.isEmpty() || entry.directory || entry.size < 0) return QObject::tr("Invalid file.");
    for (const auto& part : entry.path.split('/'))
        if (!validTransferName(part)) return QObject::tr("Invalid file name.");
    auto directory = std::make_shared<QTemporaryDir>(QDir::temp().filePath("mvp-view-XXXXXX"));
    if (!directory->isValid()) return QObject::tr("Cannot create the temporary viewer folder.");
    QByteArray key(32, '\0');
    for (int i = 0; i < 32; ++i) key[i] = char(QRandomGenerator::system()->generate() & 255);
    auto created = core::Vault::create(std::filesystem::path(directory->path().toStdWString()) / "session",
        std::string_view(key.constData(), size_t(key.size())), core::Argon2Parameters{8192, 1, 1});
    key.fill(0);
    if (!created) return QObject::tr("Could not initialize the encrypted viewer.");
    vault = std::shared_ptr<core::Vault>(new core::Vault(std::move(created.value())),
        [directory](core::Vault* v) { delete v; });
    if (canceled.load()) return QObject::tr("Canceled.");
    if (initial) {
        auto result = vault->import_bytes({reinterpret_cast<const unsigned char*>(initial->constData()),
            size_t(initial->size())}, entry.name.toStdString());
        if (!result) return QObject::tr("Could not prepare the new document.");
        id = result.value();
        return save(*initial);
    }
    auto stream = vault->begin_stream_import(entry.name.toStdString(), entry.size);
    if (!stream) return QObject::tr("This file cannot be opened in the viewer.");
    CloudSink sink(stream.value(), canceled);
    if (location.protocol == "smb") {
        QFile input(QDir(QDir::fromNativeSeparators(location.address)).filePath(entry.path));
        if (!input.open(QIODevice::ReadOnly)) return input.errorString();
        QCryptographicHash hash(QCryptographicHash::Sha256);
        while (!input.atEnd()) {
            const auto part = input.read(256 * 1024);
            if (part.isEmpty() || sink.write(part) != part.size()) return QObject::tr("Cannot read the shared file.");
            hash.addData(part);
        }
        version = hash.result();
    } else if (localToken(password)) {
        const auto result = nativeDownload(password,entry.path,{},&sink,&version,nullptr,{},entry.version);
        if (!result.ok) return result.error;
    } else {
#ifdef Q_OS_WIN
        auto result = winDavDownload(location, entry.path, password, {}, &sink, &version);
#else
        auto result = qtDavDownload(location, entry.path, password, {}, &sink, &version);
#endif
        if (!result.ok) return result.error;
    }
    if (canceled.load()) return QObject::tr("Canceled.");
    auto committed = stream.value().commit();
    if (!committed) return QObject::tr("Incomplete download. Refresh the folder and try again.");
    id = committed.value();
    existing = true;
    return {};
}

CloudDocument::Text CloudDocument::loadText(const std::atomic_bool& canceled, const std::uint64_t cap) {
    Text result;
    if (entry.path.isEmpty() || entry.directory) {
        result.error = QObject::tr("Invalid file.");
        return result;
    }
    for (const auto& part : entry.path.split('/'))
        if (!validTransferName(part)) {
            result.error = QObject::tr("Invalid file name.");
            return result;
        }
    if (canceled.load()) {
        result.error = QObject::tr("Canceled.");
        return result;
    }
    QByteArray bytes;
    if (location.protocol == QStringLiteral("smb")) {
        QString base = location.address;
        while (base.endsWith('\\') || base.endsWith('/')) base.chop(1);
        QString relative = entry.path;
        relative.replace('/', '\\');
        QFile file(base + QLatin1Char('\\') + relative);
        if (!file.open(QIODevice::ReadOnly)) {
            result.error = file.errorString();
            return result;
        }
        const qint64 want = static_cast<qint64>(std::min<std::uint64_t>(
            cap + 1U, std::numeric_limits<qint64>::max()));
        bytes = file.read(want);
        result.truncated = file.size() > static_cast<qint64>(cap);
        if (!result.truncated) {
            version = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
            existing = true;
        }
    } else if (location.protocol == QStringLiteral("webdav")) {
        const qint64 want = static_cast<qint64>(std::min<std::uint64_t>(
            cap + 1U, static_cast<std::uint64_t>(std::numeric_limits<qint64>::max())));
        const RangeRead response = readRemoteRange(location, password, entry.path, 0, want, 0, entry.version);
        if (!response.ok) {
            result.error = response.error;
            result.authRequired = response.authRequired;
            return result;
        }
        bytes = response.body;
        if (!response.validator.isEmpty()) version = response.validator;
        else if (!entry.version.isEmpty()) version = entry.version;
        existing = true;
        result.truncated = bytes.size() > static_cast<int>(std::min<std::uint64_t>(
            cap, static_cast<std::uint64_t>(std::numeric_limits<int>::max())))
            || (response.total > static_cast<qint64>(std::min<std::uint64_t>(
                cap, static_cast<std::uint64_t>(std::numeric_limits<qint64>::max()))));
    } else {
        result.error = QObject::tr("Unsupported network protocol.");
        return result;
    }
    if (result.truncated) {
        bytes.truncate(static_cast<int>(std::min<std::uint64_t>(
            cap, static_cast<std::uint64_t>(std::numeric_limits<int>::max()))));
    }
    result.body = QString::fromUtf8(bytes);
    if (result.body.startsWith(QChar(0xFEFF))) result.body.remove(0, 1);
    return result;
}

QString CloudDocument::save(const QByteArray& bytes) {
    for (const auto& part : entry.path.split('/'))
        if (!validTransferName(part)) return QObject::tr("Invalid file name.");
    QBuffer input;
    input.setData(bytes);
    input.open(QIODevice::ReadOnly);
    if (location.protocol == "smb") {
        if (existing) {
            const auto path = QDir(QDir::fromNativeSeparators(location.address)).filePath(entry.path);
            QFile current(path);
            QCryptographicHash hash(QCryptographicHash::Sha256);
            if (!current.open(QIODevice::ReadOnly) || !hash.addData(&current) || hash.result() != version)
                return QObject::tr("The shared file changed. Reopen it before saving.");
            current.close();
            QSaveFile out(path);
            if (!out.open(QIODevice::WriteOnly) || out.write(bytes) != bytes.size() || !out.commit())
                return out.errorString();
        } else {
            auto result = createRemote(location, password, entry.path, {}, &input);
            if (!result.ok) return result.error;
        }
        version = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
    } else {
        if (existing && (version.size() < 2 || !version.startsWith('"') || !version.endsWith('"')
                || version.contains('\r') || version.contains('\n')))
            return QObject::tr("This server does not supply a file version for safe editing.");
        QByteArray updated;
        auto result = createRemote(location, password, entry.path, {}, &input, false, version, &updated);
        if (!result.ok) return result.error;
        version = updated;
    }
    existing = true;
    return {};
}

QFuture<NetworkImport> NetworkBrowser::upload(QString parent, QStringList paths, QString newFolder,
        std::shared_ptr<std::atomic_bool> canceled) const {
    return QtConcurrent::run([location = location_, password = password_, parent, paths, newFolder, canceled, available = available_] {
        auto remaining = available;
        NetworkImport result;
        for (const auto& part : parent.split('/', QString::SkipEmptyParts)) {
            if (!validTransferName(part)) {
                result.error = tr("Invalid destination.");
                return result;
            }
        }
        auto send = [&](auto&& recurse, const QString& base, const QString& name,
                        const QString& local, int depth) -> bool {
            if (canceled->load()) return false;
            const QFileInfo info(local);
            const bool folder = local.isEmpty() || info.isDir();
            if (depth > 100 || !validTransferName(name) || (!local.isEmpty() &&
                    (info.isSymLink() || !info.isReadable() || (!folder && !info.isFile())))) {
                result.error = tr("Cannot upload %1. Check its name, permissions and links.").arg(name);
                return false;
            }
            const auto target = base.isEmpty() ? name : base + "/" + name;
            if (folder && !local.isEmpty() && location.protocol == "smb") {
                const auto remote = QDir(QDir::fromNativeSeparators(location.address)).filePath(target);
                if (QDir::cleanPath(remote).startsWith(QDir::cleanPath(info.absoluteFilePath()) + "/",
                        Qt::CaseInsensitive)) {
                    result.error = tr("Cannot copy a folder into itself.");
                    return false;
                }
            }
            if (!folder && remaining >= 0) {
                if (info.size() > remaining) {
                    result.error = tr("Not enough space in this vault for %1.").arg(name);
                    return false;
                }
                remaining -= info.size();
            }
            const auto transfer = createRemote(location, password, target, folder ? QString() : local);
            if (!transfer.ok) {
                result.error = transfer.error;
                result.authRequired = transfer.authRequired;
                return false;
            }
            if (folder && !local.isEmpty()) {
                const auto children = QDir(local).entryInfoList(QDir::AllEntries | QDir::Hidden
                    | QDir::System | QDir::NoDotAndDotDot);
                for (const auto& child : children)
                    if (!recurse(recurse, target, child.fileName(), child.absoluteFilePath(), depth + 1)) return false;
            }
            return true;
        };
        if (!newFolder.isEmpty()) send(send, parent, newFolder, {}, 0);
        for (const auto& path : paths)
            if (!send(send, parent, QFileInfo(path).fileName(), path, 0)) break;
        return result;
    });
}

QFuture<NetworkImport> NetworkBrowser::trash(QVector<RemoteEntry> selected,
        std::shared_ptr<std::atomic_bool> canceled) const {
    return QtConcurrent::run([location = location_, password = password_, selected, canceled] {
        NetworkImport result;
        for (const auto& entry : selected) {
            if (canceled->load()) break;
            for (const auto& part : entry.path.split('/')) {
                if (!validTransferName(part)) {
                    result.error = tr("Invalid remote path.");
                    return result;
                }
            }
            const auto response = createRemote(location, password, entry.path, {}, nullptr, true);
            if (!response.ok) {
                result.error = response.error;
                result.authRequired = response.authRequired;
                break;
            }
        }
        return result;
    });
}

QFuture<NetworkImport> NetworkBrowser::uploadVault(QString parent, std::shared_ptr<core::Vault> vault,
    QVector<qint64> ids, std::shared_ptr<std::atomic_bool> canceled) const {
    return QtConcurrent::run([location = location_, password = password_, parent, vault, ids, canceled,
                              available = available_] {
        NetworkImport result;
        auto folders = vault->list_folders();
        auto files = vault->list_videos();
        if (!folders || !files) {
            result.error = tr("Cannot read the unlocked library.");
            return result;
        }
        // Positive IDs are files. Negative IDs are virtual folders.
        struct Source { QString name; qint64 size; };
        QHash<qint64, Source> sources;
        QHash<qint64, QVector<qint64>> children;
        for (const auto& folder : folders.value()) {
            sources.insert(-folder.id, {QString::fromStdString(folder.name), 0});
            children[-folder.parent_id].append(-folder.id);
        }
        for (const auto& file : files.value()) {
            sources.insert(file.id, {QString::fromStdString(file.display_name), qint64(file.original_size)});
            children[-file.folder_id].append(file.id);
        }
        QVector<QPair<qint64, QString>> pending;
        QSet<QString> destinations;
        auto remaining = available;
        auto collect = [&](auto&& recurse, qint64 id, const QString& base, int depth) -> bool {
            if (canceled->load()) return false;
            const auto source = sources.value(id);
            if (depth > 100 || !validTransferName(source.name)) {
                result.error = tr("The selection changed or has an invalid name. Copy it again.");
                return false;
            }
            const auto path = base.isEmpty() ? source.name : base + "/" + source.name;
            if (destinations.contains(path.toCaseFolded())) {
                result.error = tr("Two selected items have the same destination: %1").arg(path);
                return false;
            }
            destinations.insert(path.toCaseFolded());
            if (remaining >= 0 && (remaining -= source.size) < 0) {
                result.error = tr("Not enough free space for this selection.");
                return false;
            }
            pending.append(qMakePair(id, path));
            if (id < 0) {
                for (auto child : children.value(id))
                    if (!recurse(recurse, child, path, depth + 1)) return false;
            }
            return true;
        };
        if (!parent.isEmpty()) {
            for (const auto& part : parent.split('/')) {
                if (!validTransferName(part)) {
                    result.error = tr("Invalid destination.");
                    return result;
                }
            }
        }
        for (auto id : ids)
            if (!collect(collect, id, parent, 0)) return result;
        for (const auto& item : pending) {
            if (canceled->load()) break;
            VaultUploadDevice stream(*vault, item.first, sources.value(item.first).size, *canceled);
            auto transfer = createRemote(location, password, item.second, {}, item.first > 0 ? &stream : nullptr);
            if (!transfer.ok) {
                result.error = transfer.error;
                result.authRequired = transfer.authRequired;
                break;
            }
        }
        return result;
    });
}

QFuture<NetworkImport> NetworkBrowser::prepareImport(QVector<RemoteEntry> selected,
    std::shared_ptr<std::atomic_bool> canceled, QString downloadFolder) const {
    return downloadSelection(location_, password_, std::move(selected), canceled, downloadFolder);
}

QFuture<NetworkImport> NetworkBrowser::downloadSelection(NetworkLocation location, QString password,
    QVector<RemoteEntry> selected, std::shared_ptr<std::atomic_bool> canceled, QString downloadFolder) {
    return QtConcurrent::run([location, password, selected, canceled, downloadFolder] {
        NetworkImport result;
        const auto base = downloadFolder.isEmpty() ? QDir::temp() : QDir(downloadFolder);
        result.staging = std::make_shared<QTemporaryDir>(base.filePath(".vault-transfer-XXXXXX"));
        if (!result.staging->isValid()) {
            result.error = tr("Could not create a temporary download folder.");
            return result;
        }
        auto copy = [&](auto&& recurse, const QVector<RemoteEntry>& entries, const QString& parent,
                        const QString& remoteParent, int depth) -> bool {
            if (depth > 100) {
                result.error = tr("This folder is nested too deeply to download.");
                return false;
            }
            for (const auto& entry : entries) {
                if (canceled->load()) return false;
                if (location.protocol == "smb" && entry.directory) {
                    const auto remote = QDir(QDir::fromNativeSeparators(location.address)).filePath(entry.path);
                    if (result.staging->path().startsWith(QDir::cleanPath(remote) + "/", Qt::CaseInsensitive)) {
                        result.error = tr("Cannot download a folder into itself.");
                        return false;
                    }
                }
                const auto& name = entry.name;
                // Keep server-supplied names inside the new, private staging directory.
                if (!validTransferName(name) || entry.path.isEmpty()
                    || entry.path.contains('\\') || entry.path.contains(':')
                    || entry.path.split('/').contains("..") || entry.path.split('/').contains(".")
                    || (depth && entry.path.section('/', 0, -2) != remoteParent)) {
                    result.error = tr("Cannot download this name: %1").arg(name);
                    return false;
                }
                const auto destination = QDir(parent).filePath(name);
                if (QFileInfo::exists(destination)) {
                    result.error = tr("Two items have the same local name: %1").arg(name);
                    return false;
                }
                if (entry.directory) {
                    if (!QDir().mkdir(destination)) {
                        result.error = tr("Could not create the temporary folder for %1.").arg(name);
                        return false;
                    }
                    const auto listing = listRemoteDirectory(location, entry.path, password);
                    if (!listing.error.isEmpty()) {
                        result.error = listing.error;
                        result.authRequired = listing.authRequired;
                        return false;
                    }
                    if (!recurse(recurse, listing.entries, destination, entry.path, depth + 1)) return false;
                } else {
                    const auto download = downloadRemoteFile(location, entry.path, password, destination);
                    if (!download.ok) {
                        result.error = download.error.isEmpty() ? tr("Could not download %1.").arg(name) : download.error;
                        result.authRequired = download.authRequired;
                        return false;
                    }
                }
                if (depth == 0) result.sources.append(destination);
            }
            return true;
        };
        if (!downloadFolder.isEmpty()) {
            for (const auto& entry : selected) {
                if (validTransferName(entry.name) && QFileInfo::exists(base.filePath(entry.name))) {
                    result.error = tr("Already exists: %1").arg(entry.name);
                    return result;
                }
            }
        }
        if (!copy(copy, selected, result.staging->path(), {}, 0)) {
            result.sources.clear();
        } else if (!downloadFolder.isEmpty()) {
            for (const auto& source : result.sources) {
                if (canceled->load()) break;
                const auto target = base.filePath(QFileInfo(source).fileName());
                if (QFileInfo::exists(target) || !QDir().rename(source, target)) {
                    result.error = tr("Cannot save %1. Check for an existing item or missing permissions.").arg(target);
                    break;
                }
            }
        }
        return result;
    });
}

void NetworkBrowser::startTransfer(TransferKind kind, const RemoteEntry& file) {
    if (file.directory || transferring_ || listing_) return;
    // The Save dialog can run a nested event loop that replaces the listing.
    const RemoteEntry entry = file;
    const int generation = listGeneration_;
    QString destination;
    if (kind == TransferKind::Save) {
        destination = WindowFilePicker::getSaveFileName(qobject_cast<QWidget*>(parent()), QStringLiteral("Save file"), entry.name);
        if (generation != listGeneration_ || destination.isEmpty()) return;
    } else {
        QString base = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
        if (base.isEmpty()) base = QDir::tempPath();
        const QString dir = QDir(base).filePath(QStringLiteral("network/") + location_.id);
        if (!QDir().mkpath(dir)) {
            emit statusChanged(QStringLiteral("Could not create the download cache."), true);
            return;
        }
        QString name = QFileInfo(entry.name).fileName();
        if (name.isEmpty() || name == "." || name == "..") name = QStringLiteral("download");
        destination = QDir(dir).filePath(name);
    }
    transferring_ = true;
    transferKind_ = kind;
    transferDestination_ = destination;
    transferName_ = entry.name;
    emit statusChanged(QStringLiteral("Downloading %1…").arg(entry.name), false);
    auto* watcher = new QFutureWatcher<RemoteTransfer>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, generation] {
        const RemoteTransfer result = watcher->result();
        watcher->deleteLater();
        if (generation != listGeneration_) return;
        transferring_ = false;
        if (!result.ok) {
            emit statusChanged(result.error.isEmpty() ? QStringLiteral("Download failed.") : result.error, true);
            if (result.authRequired) emit signInRequested();
            return;
        }
        finishTransfer(result);
    });
    const auto location = location_;
    const auto password = password_;
    const QString remotePath = entry.path;
    watcher->setFuture(QtConcurrent::run([location, password, remotePath, destination] {
        return downloadRemoteFile(location, remotePath, password, destination);
    }));
}

void NetworkBrowser::finishTransfer(const RemoteTransfer& transfer) {
    if (!transfer.ok) {
        emit statusChanged(transfer.error, true);
        return;
    }
    if (transferKind_ == TransferKind::Open) {
        emit statusChanged(QStringLiteral("Opened %1").arg(transferName_), false);
        QDesktopServices::openUrl(QUrl::fromLocalFile(transferDestination_));
    } else {
        emit statusChanged(QStringLiteral("Saved to %1").arg(transferDestination_), false);
    }
}

namespace {

QString remoteChild(const QString& parent, const QString& name) {
    return parent.isEmpty() ? name : parent + QLatin1Char('/') + name;
}

bool validRemotePath(const QString& path, const bool allowEmpty) {
    if (path.isEmpty()) return allowEmpty;
    for (const auto& part : path.split('/'))
        if (!validTransferName(part)) return false;
    return true;
}

QString smbFullPath(const NetworkLocation& location, const QString& remotePath) {
    QString base = location.address;
    while (base.endsWith('\\') || base.endsWith('/')) base.chop(1);
    QString relative = remotePath;
    relative.replace('/', '\\');
    return relative.isEmpty() ? base : base + QLatin1Char('\\') + relative;
}

RemoteTransfer downloadRemoteFileEx(const NetworkLocation& location, const QString& password,
    const QString& remotePath, const QString& destination, QIODevice* sink, QByteArray* version,
    const TransferControl* control, const std::function<void(qint64, qint64)>& progress,
    const QByteArray& expectedVersion, const std::atomic_bool* cancel) {
    RemoteTransfer result;
    if (location.protocol == QStringLiteral("smb")) {
        const QString full = smbFullPath(location, remotePath);
        const QFileInfo info(full);
        const QByteArray currentVersion = QByteArray::number(info.size()) + "-"
            + QByteArray::number(info.lastModified().toMSecsSinceEpoch());
        if (!info.exists() || !info.isFile()) {
            result.error = QStringLiteral("The shared file could not be found.");
            return result;
        }
        if (!expectedVersion.isEmpty() && currentVersion != expectedVersion) {
            result.error = QStringLiteral("This file changed on the server. Refresh the folder and try again.");
            return result;
        }
        if (version) *version = currentVersion;
        QFile input(full);
        if (!input.open(QIODevice::ReadOnly)) {
            result.error = input.errorString();
            return result;
        }
        if (!sink) QDir().mkpath(QFileInfo(destination).absolutePath());
        QFile file(destination);
        if (!sink && !file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            result.error = QStringLiteral("Could not write %1.").arg(destination);
            return result;
        }
        QIODevice* output = sink ? sink : &file;
        const qint64 total = info.size();
        qint64 done = 0;
        for (;;) {
            if (cancel && cancel->load()) {
                if (!sink) file.remove();
                result.error = QStringLiteral("Canceled.");
                return result;
            }
            if (control && !control->waitIfPaused()) {
                if (!sink) file.remove();
                result.error = QStringLiteral("Canceled.");
                return result;
            }
            const QByteArray chunk = input.read(256 * 1024);
            if (chunk.isEmpty()) break;
            if (output->write(chunk) != chunk.size()) {
                if (!sink) file.remove();
                result.error = QStringLiteral("Could not write the downloaded file.");
                return result;
            }
            done += chunk.size();
            if (progress) progress(done, total);
        }
        if (!sink) {
            file.flush();
            if (file.size() != total) {
                file.remove();
                result.error = QStringLiteral("Incomplete download.");
                return result;
            }
        }
        result.ok = true;
        return result;
    }
    if (location.protocol != QStringLiteral("webdav")) {
        result.error = QStringLiteral("Unsupported network protocol.");
        return result;
    }
    if (localToken(password))
        return nativeDownload(password, remotePath, destination, sink, version, control, progress, expectedVersion);
    QByteArray downloadedVersion;
#ifdef Q_OS_WIN
    result = winDavDownload(location, remotePath, password, destination, sink,
        &downloadedVersion, control, progress);
#else
    result = qtDavDownload(location, remotePath, password, destination, sink,
        &downloadedVersion, control, progress);
#endif
    if (result.ok && expectedVersion.size() >= 2 && expectedVersion.startsWith('"')
        && !downloadedVersion.isEmpty() && downloadedVersion != expectedVersion) {
        if (!sink) QFile::remove(destination);
        result.ok = false;
        result.error = QStringLiteral("This file changed on the server. Refresh the folder and try again.");
        return result;
    }
    if (version) *version = downloadedVersion;
    return result;
}

struct RemoteStat {
    bool ok{false};
    bool authRequired{false};
    qint64 size{-1};
    QByteArray version;
    QString error;
};

RemoteStat statRemoteFile(const NetworkLocation& location, const QString& password,
    const QString& remotePath, const QByteArray& expectedVersion) {
    RemoteStat stat;
    if (location.protocol == QStringLiteral("smb")) {
        const QString full = smbFullPath(location, remotePath);
        const QFileInfo info(full);
        if (!info.exists()) {
            stat.error = QStringLiteral("The destination was not found on the server.");
            return stat;
        }
        stat.ok = true;
        stat.size = info.isDir() ? 0 : info.size();
        stat.version = QByteArray::number(stat.size) + "-"
            + QByteArray::number(info.lastModified().toMSecsSinceEpoch());
        if (!expectedVersion.isEmpty() && stat.version != expectedVersion) {
            stat.ok = false;
            stat.error = QStringLiteral("The uploaded file did not match what the server stored.");
        }
        return stat;
    }
    const RangeRead response = readRemoteRange(location, password, remotePath, 0, 1, 0, expectedVersion);
    if (response.status == 416 && response.total == 0) {
        stat.ok = true;
        stat.size = 0;
        stat.version = response.validator;
        return stat;
    }
    if (!response.ok) {
        stat.authRequired = response.authRequired;
        stat.error = response.error;
        return stat;
    }
    if (!expectedVersion.isEmpty() && !response.validator.isEmpty()
        && response.validator != expectedVersion) {
        stat.error = QStringLiteral("The uploaded file changed before it could be verified.");
        return stat;
    }
    stat.ok = true;
    stat.size = response.total;
    stat.version = response.validator;
    return stat;
}

#ifdef Q_OS_WIN
int winWebDavVerb(const NetworkLocation& location, const QString& password, const QString& verb,
                  const QString& remotePath, const QString& extraHeaders, QString* error) {
    const QUrl url = webDavUrl(location.address, remotePath, false);
    WinHttpHandle session, connection, request;
    QString openError;
    if (!winHttpOpenRequest(url, verb, location.username, password, location.allowSelfSigned,
            &session, &connection, &request, &openError)) {
        if (error) *error = openError;
        return -1;
    }
    QString headers = extraHeaders;
    const QByteArray auth = basicAuthHeader(location.username, password);
    if (!auth.isEmpty()) headers += QStringLiteral("Authorization: ") + QString::fromLatin1(auth) + QStringLiteral("\r\n");
    const std::wstring wide = headers.toStdWString();
    if (!WinHttpSendRequest(request.value, wide.empty() ? nullptr : wide.c_str(),
            wide.empty() ? 0 : static_cast<DWORD>(-1L), WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
        || !WinHttpReceiveResponse(request.value, nullptr)) {
        if (error) *error = winHttpErrorText(GetLastError());
        return -1;
    }
    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) {
        if (error) *error = winHttpErrorText(GetLastError());
        return -1;
    }
    return static_cast<int>(status);
}
#else
int qtWebDavVerb(const NetworkLocation& location, const QString& password, const QString& verb,
                 const QString& remotePath, const QString& extraHeaders, QString* error) {
    const QUrl url = webDavUrl(location.address, remotePath, false);
    if (!url.isValid()) {
        if (error) *error = QStringLiteral("The WebDAV address is not valid.");
        return -1;
    }
    QNetworkAccessManager manager;
    configureNetworkProxy(&manager);
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("MegaVaultProtect/1.0 (network)"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    const QByteArray auth = basicAuthHeader(location.username, password);
    if (!auth.isEmpty()) request.setRawHeader("Authorization", auth);
    for (const auto& line : extraHeaders.split(QStringLiteral("\r\n"), QString::SkipEmptyParts)) {
        const int colon = line.indexOf(':');
        if (colon > 0) request.setRawHeader(line.left(colon).toLatin1().trimmed(),
            line.mid(colon + 1).trimmed().toLatin1());
    }
    auto* reply = manager.sendCustomRequest(request, verb.toLatin1());
    QObject::connect(reply, &QNetworkReply::sslErrors, reply,
        [reply](const QList<QSslError>& errors) {
            WebDavTrust::session().check(reply, errors);
        });
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (!status && error) *error = reply->errorString();
    reply->deleteLater();
    return status;
}
#endif

int webDavVerb(const NetworkLocation& location, const QString& password, const QString& verb,
               const QString& remotePath, const QString& extraHeaders, QString* error) {
    if (localToken(password)) {
        if (error) *error=QObject::tr("This operation must be performed inside the encrypted vault.");
        return -1;
    }
#ifdef Q_OS_WIN
    return winWebDavVerb(location, password, verb, remotePath, extraHeaders, error);
#else
    return qtWebDavVerb(location, password, verb, remotePath, extraHeaders, error);
#endif
}

bool deleteLocalPath(const QString& path, QString* error) {
    const QFileInfo info(path);
    if (!info.exists()) return true;
    const bool ok = info.isDir() ? QDir(path).removeRecursively() : QFile::remove(path);
    if (!ok && error) *error = QStringLiteral("Could not remove %1.").arg(path);
    return ok;
}

bool deleteRemotePath(const NetworkLocation& location, const QString& password, const QString& remotePath,
                      const bool directory, const bool permanent, const TransferControl& control,
                      bool* authRequired, QString* error) {
    if (authRequired) *authRequired = false;
    if (!control.waitIfPaused()) {
        if (error) *error = QStringLiteral("Canceled.");
        return false;
    }
    if (localToken(password)) {
        const auto result = nativePut(password,remotePath,{},{},true,{},nullptr,&control,{});
        if (error) *error=result.error;
        return result.ok;
    }
    if (location.protocol == QStringLiteral("smb")) {
        return deleteLocalPath(smbFullPath(location, remotePath), error);
    }
    if (location.protocol != QStringLiteral("webdav")) {
        if (error) *error = QStringLiteral("Unsupported network protocol.");
        return false;
    }
    int status = 0;
    if (!permanent) {
        const RemoteTransfer trash = createRemote(location, password, remotePath, {}, nullptr, true,
            {}, nullptr, &control);
        if (trash.ok) return true;
        if (trash.authRequired) {
            if (authRequired) *authRequired = true;
            if (error) *error = trash.error;
            return false;
        }
        status = 0;
    }
    if (directory) {
        const RemoteListing listing = listRemoteDirectory(location, remotePath, password);
        if (!listing.error.isEmpty()) {
            if (listing.authRequired && authRequired) *authRequired = true;
            if (error) *error = listing.error;
            return false;
        }
        for (const auto& child : listing.entries) {
            QString childError;
            if (!deleteRemotePath(location, password, child.path, child.directory, true, control,
                    authRequired, &childError)) {
                if (error) *error = childError;
                return false;
            }
        }
    }
    QString verbError;
    status = webDavVerb(location, password, QStringLiteral("DELETE"), remotePath, {}, &verbError);
    if (status == 200 || status == 204 || status == 404) return true;
    if (status == 401 || status == 403) {
        if (authRequired) *authRequired = true;
        if (error) *error = QStringLiteral("You do not have permission to delete %1.").arg(remotePath);
        return false;
    }
    if (error) *error = status > 0
        ? QStringLiteral("Could not delete %1 (HTTP %2).").arg(remotePath).arg(status)
        : (verbError.isEmpty() ? QStringLiteral("Could not delete %1.").arg(remotePath) : verbError);
    return false;
}

struct TransferEntry {
    QString name;
    QString relative;
    QString path;
    qint64 size{0};
    bool directory{false};
    QByteArray version;
};

bool collectRemoteTransfer(const NetworkLocation& location, const QString& password,
    const QString& path, const QString& prefix, int depth, const TransferControl& control,
    QVector<TransferEntry>* plan, QString* error, bool* authRequired) {
    if (depth > 100) {
        if (error) *error = QStringLiteral("This folder is nested too deeply.");
        return false;
    }
    if (!control.waitIfPaused()) {
        if (error) *error = QStringLiteral("Canceled.");
        return false;
    }
    const RemoteListing listing = listRemoteDirectory(location, path, password);
    if (!listing.error.isEmpty()) {
        if (error) *error = listing.error;
        if (authRequired) *authRequired = listing.authRequired;
        return false;
    }
    for (const auto& entry : listing.entries) {
        if (!validTransferName(entry.name)) {
            if (error) *error = QStringLiteral("Cannot transfer %1: invalid name.").arg(entry.name);
            return false;
        }
        TransferEntry item;
        item.name = entry.name;
        item.relative = prefix.isEmpty() ? entry.name : prefix + QLatin1Char('/') + entry.name;
        item.path = entry.path;
        item.size = entry.size;
        item.directory = entry.directory;
        item.version = entry.version;
        plan->append(item);
        if (entry.directory && !collectRemoteTransfer(location, password, entry.path, item.relative,
                depth + 1, control, plan, error, authRequired)) return false;
    }
    return true;
}

struct UploadPlan {
    struct Entry {
        QString name;
        QString target;
        QString local;
        qint64 vaultId{0};
        qint64 size{0};
        bool folder{false};
        bool vault{false};
    };
    QVector<Entry> items;
    int filesTotal{0};
    qint64 bytesTotal{0};
};

bool planLocalUpload(const QString& parent, const QString& name, const QString& local,
    int depth, UploadPlan* plan, QString* error) {
    if (depth > 100 || !validTransferName(name)) {
        if (error) *error = QStringLiteral("Cannot upload %1. Check its name and folder depth.").arg(name);
        return false;
    }
    const QFileInfo info(local);
    const bool folder = info.isDir();
    if (info.isSymLink() || !info.isReadable() || (!folder && !info.isFile())) {
        if (error) *error = QStringLiteral("Cannot upload %1. Check its permissions and links.").arg(name);
        return false;
    }
    UploadPlan::Entry entry;
    entry.name = name;
    entry.target = remoteChild(parent, name);
    entry.local = local;
    entry.folder = folder;
    entry.size = folder ? 0 : info.size();
    plan->items.append(entry);
    if (!folder) {
        ++plan->filesTotal;
        plan->bytesTotal += entry.size;
        return true;
    }
    const auto children = QDir(local).entryInfoList(QDir::AllEntries | QDir::Hidden
        | QDir::System | QDir::NoDotAndDotDot);
    for (const auto& child : children) {
        if (!planLocalUpload(entry.target, child.fileName(), child.absoluteFilePath(),
                depth + 1, plan, error)) return false;
    }
    return true;
}

RemoteTransferOutcome runUploadPlan(const NetworkLocation& location, const QString& password,
    const std::shared_ptr<core::Vault>& vault, const UploadPlan& plan,
    const TransferControl& control, const TransferProgressFn& progress) {
    RemoteTransferOutcome outcome;
    int filesDone = 0;
    qint64 bytesDone = 0;
    if (progress) progress({QString(), 0, plan.filesTotal, 0, plan.bytesTotal, 0, 0});
    for (const auto& item : plan.items) {
        if (!control.waitIfPaused()) {
            outcome.canceled = true;
            outcome.error = QStringLiteral("Canceled.");
            return outcome;
        }
        if (item.folder) {
            if (progress) progress({item.name, filesDone, plan.filesTotal, bytesDone,
                plan.bytesTotal, 0, 0});
            const RemoteTransfer created = createRemote(location, password, item.target, {}, nullptr,
                false, {}, nullptr, &control);
            if (!created.ok) {
                outcome.error = created.error;
                outcome.authRequired = created.authRequired;
                outcome.canceled = control.canceled();
                return outcome;
            }
            continue;
        }
        if (progress) progress({item.name, filesDone, plan.filesTotal, bytesDone,
            plan.bytesTotal, 0, item.size});
        QByteArray revision;
        RemoteTransfer transfer;
        const auto onSent = [&](qint64 sent) {
            if (progress) progress({item.name, filesDone, plan.filesTotal,
                bytesDone + std::min(sent, item.size), plan.bytesTotal,
                std::min(sent, item.size), item.size});
        };
        std::atomic_bool neverStop{false};
        const std::atomic_bool& stop = control.stop ? *control.stop : neverStop;
        if (item.vault) {
            if (!vault || !vault->is_unlocked()) {
                outcome.error = QStringLiteral("The local vault is locked.");
                return outcome;
            }
            VaultUploadDevice stream(*vault, item.vaultId, item.size, stop);
            transfer = createRemote(location, password, item.target, {}, &stream, false, {},
                &revision, &control, onSent);
        } else {
            transfer = createRemote(location, password, item.target, item.local, nullptr, false,
                {}, &revision, &control, onSent);
        }
        if (!transfer.ok) {
            outcome.error = transfer.error;
            outcome.authRequired = transfer.authRequired;
            outcome.canceled = control.canceled();
            return outcome;
        }
        const RemoteStat stored = statRemoteFile(location, password, item.target, revision);
        if (!stored.ok) {
            outcome.error = stored.error.isEmpty()
                ? QStringLiteral("Uploaded %1 could not be verified.").arg(item.name) : stored.error;
            outcome.authRequired = stored.authRequired;
            return outcome;
        }
        if (stored.size >= 0 && stored.size != item.size) {
            outcome.error = QStringLiteral("The server stored a different size for %1.").arg(item.name);
            return outcome;
        }
        if (!revision.isEmpty() && !stored.version.isEmpty() && revision != stored.version) {
            outcome.error = QStringLiteral("The uploaded version of %1 did not match.").arg(item.name);
            return outcome;
        }
        bytesDone += item.size;
        ++filesDone;
        if (progress) progress({item.name, filesDone, plan.filesTotal, bytesDone,
            plan.bytesTotal, item.size, item.size});
    }
    outcome.ok = true;
    return outcome;
}

RemoteTransferOutcome planDownload(const NetworkLocation& location, const QString& password,
    const QVector<RemoteEntry>& selected, const TransferControl& control,
    QVector<TransferEntry>* plan, QString* error, bool* authRequired) {
    RemoteTransferOutcome outcome;
    for (const auto& entry : selected) {
        if (!validTransferName(entry.name)) {
            outcome.error = QStringLiteral("Cannot download %1: invalid name.").arg(entry.name);
            return outcome;
        }
        TransferEntry item;
        item.name = entry.name;
        item.relative = entry.name;
        item.path = entry.path;
        item.size = entry.size;
        item.directory = entry.directory;
        item.version = entry.version;
        plan->append(item);
        if (entry.directory && !collectRemoteTransfer(location, password, entry.path, item.relative,
                1, control, plan, error, authRequired)) {
            outcome.error = *error;
            return outcome;
        }
    }
    outcome.ok = true;
    return outcome;
}

RemoteTransferOutcome deleteSelectedRemote(const NetworkLocation& location, const QString& password,
    const QVector<RemoteEntry>& selected, const bool permanent, const TransferControl& control,
    const TransferProgressFn& progress) {
    RemoteTransferOutcome outcome;
    QVector<TransferEntry> plan;
    QString planError;
    bool planAuth = false;
    for (const auto& entry : selected) {
        TransferEntry root;
        root.name = entry.name;
        root.relative = entry.name;
        root.path = entry.path;
        root.size = entry.size;
        root.directory = entry.directory;
        root.version = entry.version;
        plan.append(root);
        if (entry.directory && !collectRemoteTransfer(location, password, entry.path, entry.name,
                1, control, &plan, &planError, &planAuth)) {
            outcome.error = planError;
            outcome.authRequired = planAuth;
            return outcome;
        }
    }
    const int filesTotal = plan.size();
    int filesDone = 0;
    qint64 bytesTotal = 0;
    for (const auto& item : plan) if (!item.directory) bytesTotal += item.size;
    qint64 bytesDone = 0;
    if (progress) progress({QString(), 0, filesTotal, 0, bytesTotal, 0, 0});
    for (const auto& entry : selected) {
        if (!control.waitIfPaused()) {
            outcome.canceled = true;
            outcome.error = QStringLiteral("Canceled.");
            return outcome;
        }
        if (progress) progress({entry.name, filesDone, filesTotal, bytesDone, bytesTotal, 0, 0});
        bool auth = false;
        QString error;
        if (!deleteRemotePath(location, password, entry.path, entry.directory, permanent, control,
                &auth, &error)) {
            outcome.error = error;
            outcome.authRequired = auth;
            outcome.canceled = control.canceled();
            return outcome;
        }
        for (const auto& item : plan) {
            if (item.relative == entry.name
                || item.relative.startsWith(entry.name + QLatin1Char('/'))) {
                ++filesDone;
                if (!item.directory) bytesDone += item.size;
            }
        }
        if (progress) progress({entry.name, filesDone, filesTotal, bytesDone, bytesTotal, 0, 0});
    }
    outcome.ok = true;
    return outcome;
}

RemoteTransferOutcome copyPlannedRemote(const NetworkLocation& sourceLocation,
    const QString& sourcePassword, const NetworkLocation& targetLocation, const QString& targetPassword,
    const QString& targetParent, const QVector<TransferEntry>& plan,
    const TransferControl& control, const TransferProgressFn& progress) {
    RemoteTransferOutcome outcome;
    int filesTotal = 0;
    qint64 bytesTotal = 0;
    for (const auto& item : plan) {
        if (!item.directory) {
            ++filesTotal;
            bytesTotal += item.size;
        }
    }
    int filesDone = 0;
    qint64 bytesDone = 0;
    if (progress) progress({QString(), 0, filesTotal, 0, bytesTotal, 0, 0});
    for (const auto& item : plan) {
        if (!control.waitIfPaused()) {
            outcome.canceled = true;
            outcome.error = QStringLiteral("Canceled.");
            return outcome;
        }
        const QString target = remoteChild(targetParent, item.relative);
        if (item.directory) {
            if (progress) progress({item.name, filesDone, filesTotal, bytesDone, bytesTotal, 0, 0});
            const RemoteTransfer made = createRemote(targetLocation, targetPassword, target, {},
                nullptr, false, {}, nullptr, &control);
            if (!made.ok) {
                outcome.error = made.error;
                outcome.authRequired = made.authRequired;
                outcome.canceled = control.canceled();
                return outcome;
            }
            continue;
        }
        if (progress) progress({item.name, filesDone, filesTotal, bytesDone, bytesTotal, 0, item.size});
        QByteArray revision;
        RemoteTransfer transfer;
        const auto onSent = [&](qint64 sent) {
            if (progress) progress({item.name, filesDone, filesTotal,
                bytesDone + std::min(sent, item.size), bytesTotal,
                std::min(sent, item.size), item.size});
        };
        if (sourceLocation.protocol == QStringLiteral("smb")) {
            QFile input(smbFullPath(sourceLocation, item.path));
            if (!input.open(QIODevice::ReadOnly)) {
                outcome.error = input.errorString();
                return outcome;
            }
            transfer = createRemote(targetLocation, targetPassword, target, {}, &input, false, {},
                &revision, &control, onSent);
        } else {
            RemoteEntry sourceEntry;
            sourceEntry.name = item.name;
            sourceEntry.path = item.path;
            sourceEntry.size = item.size;
            sourceEntry.version = item.version;
            ProbeByteSource source(sourceLocation, sourcePassword, sourceEntry, control.stop.get());
            QFile input;
            QIODevice* stream = nullptr;
            class SourceDevice final : public QIODevice {
            public:
                SourceDevice(ProbeByteSource& source, const TransferControl& control)
                    : source_(source), control_(control) {
                    open(QIODevice::ReadOnly | QIODevice::Unbuffered);
                }
                qint64 size() const override { return source_.size(); }
                bool isSequential() const override { return false; }
                qint64 bytesAvailable() const override {
                    const qint64 total = source_.size();
                    return total >= 0 ? std::max<qint64>(0, total - pos()) : 0;
                }
            private:
                qint64 readData(char* data, qint64 maxSize) override {
                    if (!control_.waitIfPaused()) return -1;
                    const int want = static_cast<int>(std::min<qint64>(maxSize, 256 * 1024));
                    return source_.read(reinterpret_cast<unsigned char*>(data), want);
                }
                qint64 writeData(const char*, qint64) override { return -1; }
                ProbeByteSource& source_;
                const TransferControl& control_;
            } device(source, control);
            stream = &device;
            transfer = createRemote(targetLocation, targetPassword, target, {}, stream, false, {},
                &revision, &control, onSent);
            if (!transfer.ok && !source.error().isEmpty() && !control.canceled())
                transfer.error = source.error();
        }
        if (!transfer.ok) {
            outcome.error = transfer.error;
            outcome.authRequired = transfer.authRequired;
            outcome.canceled = control.canceled();
            return outcome;
        }
        const RemoteStat stored = statRemoteFile(targetLocation, targetPassword, target, revision);
        if (!stored.ok) {
            outcome.error = stored.error.isEmpty()
                ? QStringLiteral("Copied %1 could not be verified.").arg(item.name) : stored.error;
            outcome.authRequired = stored.authRequired;
            return outcome;
        }
        if (stored.size >= 0 && stored.size != item.size) {
            outcome.error = QStringLiteral("The destination stored a different size for %1.").arg(item.name);
            return outcome;
        }
        if (!revision.isEmpty() && !stored.version.isEmpty() && revision != stored.version) {
            outcome.error = QStringLiteral("The copied version of %1 did not match.").arg(item.name);
            return outcome;
        }
        bytesDone += item.size;
        ++filesDone;
        if (progress) progress({item.name, filesDone, filesTotal, bytesDone,
            bytesTotal, item.size, item.size});
    }
    outcome.ok = true;
    return outcome;
}

class ImportSink final : public QIODevice {
public:
    ImportSink(core::StreamImport& stream, const TransferControl& control)
        : stream_(stream), control_(control) {
        open(QIODevice::WriteOnly | QIODevice::Unbuffered);
    }
    bool isSequential() const override { return true; }
private:
    qint64 readData(char*, qint64) override { return -1; }
    qint64 writeData(const char* data, qint64 length) override {
        if (!control_.waitIfPaused()) return -1;
        return stream_.append({reinterpret_cast<const unsigned char*>(data),
            static_cast<std::size_t>(length)}) ? length : -1;
    }
    core::StreamImport& stream_;
    const TransferControl& control_;
};

} // namespace

void revokeVaultSession(const NetworkLocation& location, const QString& session) {
    if (localToken(session)) { dropNativeSession(session); return; }
    if (!session.startsWith("mvp-session.")) return;
    QtConcurrent::run([location, session] {
        QString error;
        webDavVerb(location, session, QStringLiteral("MVPLOCK"), {}, {}, &error);
    });
}

RemoteTransferOutcome uploadRemotePaths(const NetworkLocation& location, const QString& password,
    const QString& parent, const QStringList& paths, const QString& newFolder,
    const TransferControl& control, const TransferProgressFn& progress) {
    RemoteTransferOutcome outcome;
    if (!validRemotePath(parent, true)) {
        outcome.error = QStringLiteral("Invalid destination.");
        return outcome;
    }
    UploadPlan plan;
    QString planError;
    if (!newFolder.isEmpty()) {
        if (!validTransferName(newFolder)) {
            outcome.error = QStringLiteral("Choose a folder name without path separators.");
            return outcome;
        }
        UploadPlan::Entry folder;
        folder.name = newFolder;
        folder.target = remoteChild(parent, newFolder);
        folder.folder = true;
        plan.items.append(folder);
    }
    for (const auto& raw : paths) {
        QString path = raw;
        while (path.size() > 1 && (path.endsWith('/') || path.endsWith('\\'))) path.chop(1);
        const QFileInfo info(path);
        if (!planLocalUpload(parent, info.fileName(), path, 0, &plan, &planError)) {
            outcome.error = planError;
            return outcome;
        }
    }
    return runUploadPlan(location, password, {}, plan, control, progress);
}

RemoteTransferOutcome uploadRemoteVault(const NetworkLocation& location, const QString& password,
    const QString& parent, std::shared_ptr<core::Vault> vault, QVector<qint64> ids,
    const TransferControl& control, const TransferProgressFn& progress, bool move) {
    RemoteTransferOutcome outcome;
    if (!validRemotePath(parent, true)) {
        outcome.error = QStringLiteral("Invalid destination.");
        return outcome;
    }
    if (!vault || !vault->is_unlocked()) {
        outcome.error = QStringLiteral("The local vault is locked.");
        return outcome;
    }
    auto folders = vault->list_folders();
    auto files = vault->list_videos();
    if (!folders || !files) {
        outcome.error = QStringLiteral("Cannot read the unlocked library.");
        return outcome;
    }
    struct Source { QString name; qint64 size; bool folder; };
    QHash<qint64, Source> sources;
    QHash<qint64, QVector<qint64>> children;
    for (const auto& folder : folders.value()) {
        sources.insert(-folder.id, {QString::fromStdString(folder.name), 0, true});
        children[-folder.parent_id].append(-folder.id);
    }
    for (const auto& file : files.value()) {
        sources.insert(file.id, {QString::fromStdString(file.display_name),
            qint64(file.original_size), false});
        children[-file.folder_id].append(file.id);
    }
    UploadPlan plan;
    QSet<QString> destinations;
    auto collect = [&](auto&& recurse, qint64 id, const QString& base, int depth) -> bool {
        if (!control.waitIfPaused()) return false;
        const auto source = sources.value(id);
        if (depth > 100 || !validTransferName(source.name)) {
            outcome.error = QStringLiteral("The selection changed or has an invalid name. Copy it again.");
            return false;
        }
        const QString target = remoteChild(base, source.name);
        if (destinations.contains(target.toCaseFolded())) {
            outcome.error = QStringLiteral("Two selected items have the same destination: %1").arg(target);
            return false;
        }
        destinations.insert(target.toCaseFolded());
        UploadPlan::Entry entry;
        entry.name = source.name;
        entry.target = target;
        entry.folder = source.folder;
        entry.vault = true;
        if (source.folder) {
            plan.items.append(entry);
            for (const auto child : children.value(id))
                if (!recurse(recurse, child, target, depth + 1)) return false;
        } else {
            entry.vaultId = id;
            entry.size = source.size;
            plan.items.append(entry);
            ++plan.filesTotal;
            plan.bytesTotal += entry.size;
        }
        return true;
    };
    for (const auto id : ids)
        if (!collect(collect, id, parent, 0)) return outcome;
    const RemoteTransferOutcome uploaded = runUploadPlan(location, password, vault, plan, control, progress);
    if (!uploaded.ok) return uploaded;
    if (move) {
        QSet<qint64> selectedFolders;
        for (const auto id : ids) if (id < 0) selectedFolders.insert(-id);
        for (const auto id : ids) {
            if (!control.waitIfPaused()) {
                outcome.canceled = true;
                outcome.error = QStringLiteral("Canceled.");
                return outcome;
            }
            if (id < 0) {
                // Descendants of a selected folder disappear with it.
                bool covered = false;
                const auto& folderList = folders.value();
                const auto folder = std::find_if(folderList.begin(), folderList.end(),
                    [id](const core::FolderInfo& f) { return -f.id == id; });
                if (folder != folderList.end()) {
                    qint64 parentId = folder->parent_id;
                    for (int guard = 0; guard < 64 && parentId != 0; ++guard) {
                        if (selectedFolders.contains(parentId)) { covered = true; break; }
                        const auto up = std::find_if(folderList.begin(), folderList.end(),
                            [parentId](const core::FolderInfo& f) { return f.id == parentId; });
                        if (up == folderList.end()) break;
                        parentId = up->parent_id;
                    }
                }
                if (covered) continue;
                const auto removed = vault->remove_folder(-id);
                if (!removed) {
                    outcome.error = QStringLiteral("Copied, but the local folder could not be removed.");
                    return outcome;
                }
            } else {
                bool covered = false;
                const auto& fileList = files.value();
                const auto file = std::find_if(fileList.begin(), fileList.end(),
                    [id](const core::VideoInfo& f) { return f.id == id; });
                if (file != fileList.end()) covered = selectedFolders.contains(file->folder_id);
                if (covered) continue;
                const auto removed = vault->remove_video(id);
                if (!removed) {
                    outcome.error = QStringLiteral("Copied, but the local item could not be removed.");
                    return outcome;
                }
            }
        }
    }
    outcome.ok = true;
    return outcome;
}

RemoteTransferOutcome downloadRemoteToFolder(const NetworkLocation& location, const QString& password,
    QVector<RemoteEntry> selected, const QString& destinationFolder,
    const TransferControl& control, const TransferProgressFn& progress, bool move) {
    RemoteTransferOutcome outcome;
    if (!QDir().mkpath(destinationFolder)) {
        outcome.error = QStringLiteral("Could not create the destination folder.");
        return outcome;
    }
    QVector<TransferEntry> plan;
    QString planError;
    bool planAuth = false;
    outcome = planDownload(location, password, selected, control, &plan, &planError, &planAuth);
    if (!outcome.ok) return outcome;
    int filesTotal = 0;
    qint64 bytesTotal = 0;
    for (const auto& item : plan) {
        if (!item.directory) {
            ++filesTotal;
            bytesTotal += item.size;
        }
    }
    for (const auto& entry : selected) {
        if (QFileInfo::exists(QDir(destinationFolder).filePath(entry.name))) {
            outcome.error = QStringLiteral("Already exists: %1").arg(entry.name);
            return outcome;
        }
    }
    int filesDone = 0;
    qint64 bytesDone = 0;
    if (progress) progress({QString(), 0, filesTotal, 0, bytesTotal, 0, 0});
    for (const auto& item : plan) {
        if (!control.waitIfPaused()) {
            outcome.canceled = true;
            outcome.error = QStringLiteral("Canceled.");
            return outcome;
        }
        const QString destination = QDir(destinationFolder).filePath(item.relative);
        if (item.directory) {
            if (!QDir().mkpath(destination)) {
                outcome.error = QStringLiteral("Could not create %1.").arg(item.relative);
                return outcome;
            }
            continue;
        }
        if (progress) progress({item.name, filesDone, filesTotal, bytesDone, bytesTotal, 0, item.size});
        QDir().mkpath(QFileInfo(destination).absolutePath());
        const QString temp = destination + QStringLiteral(".mvp-download");
        QFile::remove(temp);
        const auto onBytes = [&](qint64 done, qint64) {
            if (progress) progress({item.name, filesDone, filesTotal,
                bytesDone + std::min(done, item.size), bytesTotal,
                std::min(done, item.size), item.size});
        };
        const RemoteTransfer downloaded = downloadRemoteFileEx(location, password, item.path, temp,
            nullptr, nullptr, &control, onBytes, item.version, control.stop.get());
        if (!downloaded.ok) {
            QFile::remove(temp);
            outcome.error = downloaded.error;
            outcome.authRequired = downloaded.authRequired;
            outcome.canceled = control.canceled();
            return outcome;
        }
        const QFileInfo info(temp);
        if (item.size >= 0 && info.size() != item.size) {
            QFile::remove(temp);
            outcome.error = QStringLiteral("The downloaded size of %1 did not match.").arg(item.name);
            return outcome;
        }
        QFile::remove(destination);
        if (!QFile::rename(temp, destination)) {
            QFile::remove(temp);
            outcome.error = QStringLiteral("Could not finalize %1.").arg(item.relative);
            return outcome;
        }
        bytesDone += std::max<qint64>(0, item.size);
        ++filesDone;
        if (progress) progress({item.name, filesDone, filesTotal, bytesDone, bytesTotal,
            item.size, item.size});
    }
    if (move) {
        const RemoteTransferOutcome removed = deleteSelectedRemote(location, password, selected,
            false, control, progress);
        if (!removed.ok) {
            outcome.error = removed.error.isEmpty()
                ? QStringLiteral("Downloaded, but the source could not be removed.") : removed.error;
            outcome.authRequired = removed.authRequired;
            return outcome;
        }
    }
    outcome.ok = true;
    return outcome;
}

RemoteTransferOutcome importRemoteToVault(const NetworkLocation& location, const QString& password,
    QVector<RemoteEntry> selected, std::shared_ptr<core::Vault> vault, const qint64 folderId,
    const TransferControl& control, const TransferProgressFn& progress, bool move) {
    RemoteTransferOutcome outcome;
    if (!vault || !vault->is_unlocked()) {
        outcome.error = QStringLiteral("The local vault is locked.");
        return outcome;
    }
    QVector<TransferEntry> plan;
    QString planError;
    bool planAuth = false;
    outcome = planDownload(location, password, selected, control, &plan, &planError, &planAuth);
    if (!outcome.ok) return outcome;
    int filesTotal = 0;
    qint64 bytesTotal = 0;
    for (const auto& item : plan) {
        if (!item.directory) {
            ++filesTotal;
            bytesTotal += item.size;
        }
    }
    QHash<QString, std::int64_t> folders;
    QVector<std::int64_t> createdFolders;
    folders.insert(QString(), folderId);
    int filesDone = 0;
    qint64 bytesDone = 0;
    if (progress) progress({QString(), 0, filesTotal, 0, bytesTotal, 0, 0});
    auto fail = [&](const QString& error, bool auth, bool canceled) {
        if (filesDone == 0) {
            for (auto it = createdFolders.rbegin(); it != createdFolders.rend(); ++it)
                (void)vault->remove_folder(*it);
        }
        outcome.error = error;
        outcome.authRequired = auth;
        outcome.canceled = canceled;
        return outcome;
    };
    for (const auto& item : plan) {
        if (!control.waitIfPaused()) return fail(QStringLiteral("Canceled."), false, true);
        const QString parentRel = item.relative.contains('/')
            ? item.relative.left(item.relative.lastIndexOf('/')) : QString();
        if (item.directory) {
            if (progress) progress({item.name, filesDone, filesTotal, bytesDone, bytesTotal, 0, 0});
            const auto parentId = folders.value(parentRel, -1);
            if (parentId < 0) return fail(QStringLiteral("Internal folder mapping error."), false, false);
            auto created = vault->create_folder(parentId, item.name.toStdString());
            if (!created) {
                return fail(QString::fromStdString(core::user_message(created.error().code).data()),
                    false, false);
            }
            folders.insert(item.relative, created.value());
            createdFolders.append(created.value());
            continue;
        }
        if (progress) progress({item.name, filesDone, filesTotal, bytesDone, bytesTotal, 0, item.size});
        const auto parentId = folders.value(parentRel, -1);
        if (parentId < 0) return fail(QStringLiteral("Internal folder mapping error."), false, false);
        auto begun = vault->begin_stream_import(item.name.toUtf8().toStdString(),
            static_cast<std::uint64_t>(std::max<qint64>(0, item.size)), parentId);
        if (!begun) {
            return fail(QString::fromStdString(core::user_message(begun.error().code).data()),
                false, false);
        }
        core::StreamImport import = std::move(begun.value());
        ImportSink sink(import, control);
        const auto onBytes = [&](qint64 done, qint64) {
            if (progress) progress({item.name, filesDone, filesTotal,
                bytesDone + std::min(done, item.size), bytesTotal,
                std::min(done, item.size), item.size});
        };
        const RemoteTransfer downloaded = downloadRemoteFileEx(location, password, item.path, {},
            &sink, nullptr, &control, onBytes, item.version, control.stop.get());
        if (!downloaded.ok) {
            import.abort();
            return fail(downloaded.error, downloaded.authRequired, control.canceled());
        }
        if (!control.waitIfPaused()) {
            import.abort();
            return fail(QStringLiteral("Canceled."), false, true);
        }
        auto committed = import.commit();
        if (!committed) {
            import.abort();
            return fail(QStringLiteral("Incomplete download of %1.").arg(item.name), false, false);
        }
        bytesDone += std::max<qint64>(0, item.size);
        ++filesDone;
        if (progress) progress({item.name, filesDone, filesTotal, bytesDone, bytesTotal,
            item.size, item.size});
    }
    if (move) {
        const RemoteTransferOutcome removed = deleteSelectedRemote(location, password, selected,
            false, control, progress);
        if (!removed.ok) {
            outcome.error = removed.error.isEmpty()
                ? QStringLiteral("Imported, but the source could not be removed.") : removed.error;
            outcome.authRequired = removed.authRequired;
            return outcome;
        }
    }
    outcome.ok = true;
    return outcome;
}

RemoteTransferOutcome copyRemoteEntries(const NetworkLocation& sourceLocation, const QString& sourcePassword,
    QVector<RemoteEntry> selected, const NetworkLocation& targetLocation, const QString& targetPassword,
    const QString& targetParent, const TransferControl& control, const TransferProgressFn& progress,
    bool move) {
    RemoteTransferOutcome outcome;
    if (!validRemotePath(targetParent, true)) {
        outcome.error = QStringLiteral("Invalid destination.");
        return outcome;
    }
    QVector<TransferEntry> plan;
    QString planError;
    bool planAuth = false;
    outcome = planDownload(sourceLocation, sourcePassword, selected, control, &plan, &planError, &planAuth);
    if (!outcome.ok) return outcome;
    if (sourceLocation.id == targetLocation.id && sourceLocation.address == targetLocation.address) {
        for (const auto& entry : selected) {
            const QString target = remoteChild(targetParent, entry.name);
            if (target == entry.path || target.startsWith(entry.path + QLatin1Char('/'))) {
                outcome.error = QStringLiteral("Cannot copy a folder into itself.");
                return outcome;
            }
        }
    }
    const RemoteTransferOutcome copied = copyPlannedRemote(sourceLocation, sourcePassword,
        targetLocation, targetPassword, targetParent, plan, control, progress);
    if (!copied.ok) return copied;
    if (move) {
        const RemoteTransferOutcome removed = deleteSelectedRemote(sourceLocation, sourcePassword,
            selected, false, control, progress);
        if (!removed.ok) {
            outcome.error = removed.error.isEmpty()
                ? QStringLiteral("Copied, but the source could not be removed.") : removed.error;
            outcome.authRequired = removed.authRequired;
            return outcome;
        }
    }
    outcome.ok = true;
    return outcome;
}

RemoteTransferOutcome moveRemoteEntry(const NetworkLocation& location, const QString& password,
    const RemoteEntry& entry, const QString& newParent, const QString& newName,
    const TransferControl& control, const TransferProgressFn& progress) {
    RemoteTransferOutcome outcome;
    if (entry.path.isEmpty() || !validTransferName(entry.name) || !validTransferName(newName)
        || !validRemotePath(newParent, true)) {
        outcome.error = QStringLiteral("Choose a name without path separators.");
        return outcome;
    }
    const QString target = remoteChild(newParent, newName);
    if (target == entry.path) {
        outcome.ok = true;
        return outcome;
    }
    if (entry.directory && (target == entry.path || target.startsWith(entry.path + QLatin1Char('/')))) {
        outcome.error = QStringLiteral("Cannot move a folder into itself.");
        return outcome;
    }
    if (progress) progress({entry.name, 0, entry.directory ? 0 : 1, 0, entry.size, 0, entry.size});
    if (!control.waitIfPaused()) {
        outcome.canceled = true;
        outcome.error = QStringLiteral("Canceled.");
        return outcome;
    }
    if (location.protocol == QStringLiteral("smb")) {
        const QString sourceFull = smbFullPath(location, entry.path);
        const QString targetFull = smbFullPath(location, target);
        if (QFileInfo::exists(targetFull)) {
            outcome.error = QStringLiteral("Already exists: %1").arg(target);
            return outcome;
        }
        const QFileInfo sourceInfo(sourceFull);
        const bool ok = sourceInfo.isDir() ? QDir().rename(sourceFull, targetFull)
                                            : QFile::rename(sourceFull, targetFull);
        if (!ok) {
            outcome.error = QStringLiteral("Could not move %1. Check permissions and the destination.").arg(entry.name);
            return outcome;
        }
        if (progress) progress({newName, entry.directory ? 0 : 1, entry.directory ? 0 : 1,
            entry.size, entry.size, entry.size, entry.size});
        outcome.ok = true;
        return outcome;
    }
    if (location.protocol != QStringLiteral("webdav")) {
        outcome.error = QStringLiteral("Unsupported network protocol.");
        return outcome;
    }
    if (localToken(password)) {
        auto state = localSession(password);
        if (!state) { outcome.error = QObject::tr("Vault locked."); return outcome; }
        std::lock_guard lock(state->guard);
        const auto id = state->ids.value(entry.path);
        const auto folder = state->ids.value(newParent, 1);
        if (!state->failure.isEmpty() || !id || folder>0 || state->ids.contains(target)) {
            outcome.error=QObject::tr("Invalid or conflicting destination.");
            return outcome;
        }
        const bool sameParent = state->parent(entry.path) == newParent;
        if (!sameParent && newName != entry.name) {
            outcome.error=QObject::tr("Move and rename separately in an encrypted vault.");
            return outcome;
        }
        auto result = id<0 ? (sameParent ? state->vault->rename_folder(-id,newName.toStdString())
                                        : state->vault->move_folder(-id,-folder))
                           : (sameParent ? state->vault->rename_video(id,newName.toStdString())
                                        : state->vault->move_video(id,-folder));
        outcome.ok = bool(result) && state->publish();
        if (!outcome.ok) outcome.error=state->failure.isEmpty()?QObject::tr("Could not move encrypted entry."):state->failure;
        return outcome;
    }
    QString destUrl = webDavUrl(location.address, target, entry.directory).toString(QUrl::FullyEncoded);
    QString verbError;
    const int status = webDavVerb(location, password, QStringLiteral("MOVE"), entry.path,
        QStringLiteral("Destination: ") + destUrl + QStringLiteral("\r\nOverwrite: F\r\n"), &verbError);
    if (status == 201 || status == 204) {
        if (progress) progress({newName, entry.directory ? 0 : 1, entry.directory ? 0 : 1,
            entry.size, entry.size, entry.size, entry.size});
        outcome.ok = true;
        return outcome;
    }
    if (status == 401 || status == 403) {
        outcome.authRequired = true;
        outcome.error = QStringLiteral("You do not have permission to move %1.").arg(entry.name);
        return outcome;
    }
    if (status == 412 || status == 409) {
        outcome.error = QStringLiteral("Already exists or the destination folder is missing: %1").arg(target);
        return outcome;
    }
    // A server without MOVE: copy, verify, then remove the original.
    if (status != 405 && status != 501 && status != 0) {
        outcome.error = QStringLiteral("Could not move %1 (HTTP %2).").arg(entry.name).arg(status);
        return outcome;
    }
    RemoteEntry renamed = entry;
    renamed.name = newName;
    QVector<RemoteEntry> one;
    one.append(renamed);
    const RemoteTransferOutcome copied = copyRemoteEntries(location, password, one,
        location, password, newParent, control, progress, false);
    if (!copied.ok) return copied;
    bool auth = false;
    QString error;
    if (!deleteRemotePath(location, password, entry.path, entry.directory, false, control,
            &auth, &error)) {
        outcome.error = error.isEmpty()
            ? QStringLiteral("Copied, but the original could not be removed.") : error;
        outcome.authRequired = auth;
        return outcome;
    }
    outcome.ok = true;
    return outcome;
}

RemoteTransferOutcome deleteRemoteEntries(const NetworkLocation& location, const QString& password,
    QVector<RemoteEntry> selected, const bool permanent,
    const TransferControl& control, const TransferProgressFn& progress) {
    return deleteSelectedRemote(location, password, selected, permanent, control, progress);
}

RemoteTransferOutcome saveRemoteFile(const NetworkLocation& location, const QString& password,
    const RemoteEntry& entry, const QString& destination,
    const TransferControl& control, const TransferProgressFn& progress) {
    RemoteTransferOutcome outcome;
    if (entry.directory || entry.path.isEmpty() || destination.isEmpty()) {
        outcome.error = QStringLiteral("Invalid download.");
        return outcome;
    }
    const QString parent = QFileInfo(destination).absolutePath();
    if (!QDir().mkpath(parent)) {
        outcome.error = QStringLiteral("Could not create %1.").arg(parent);
        return outcome;
    }
    const QString temp = destination + QStringLiteral(".mvp-download");
    QFile::remove(temp);
    if (progress) progress({entry.name, 0, 1, 0, entry.size, 0, entry.size});
    const auto onBytes = [&](qint64 done, qint64) {
        if (progress) progress({entry.name, 0, 1, std::min(done, entry.size), entry.size,
            std::min(done, entry.size), entry.size});
    };
    const RemoteTransfer downloaded = downloadRemoteFileEx(location, password, entry.path, temp,
        nullptr, nullptr, &control, onBytes, entry.version, control.stop.get());
    if (!downloaded.ok) {
        QFile::remove(temp);
        outcome.error = downloaded.error;
        outcome.authRequired = downloaded.authRequired;
        outcome.canceled = control.canceled();
        return outcome;
    }
    const QFileInfo info(temp);
    if (entry.size >= 0 && info.size() != entry.size) {
        QFile::remove(temp);
        outcome.error = QStringLiteral("The downloaded size did not match.");
        return outcome;
    }
    QFile::remove(destination);
    if (!QFile::rename(temp, destination)) {
        QFile::remove(temp);
        outcome.error = QStringLiteral("Could not save to %1.").arg(destination);
        return outcome;
    }
    if (progress) progress({entry.name, 1, 1, entry.size, entry.size, entry.size, entry.size});
    outcome.ok = true;
    return outcome;
}

QFuture<RemoteTransferOutcome> saveRemoteFileAsync(NetworkLocation location, QString password,
    RemoteEntry entry, QString destination, TransferControl control) {
    return QtConcurrent::run([location = std::move(location), password = std::move(password),
        entry = std::move(entry), destination = std::move(destination), control] {
        return saveRemoteFile(location, password, entry, destination, control, {});
    });
}

namespace {
class SmbFileByteSource final : public ByteSource {
public:
    explicit SmbFileByteSource(const QString& path) : file_(path) {
        opened_ = file_.open(QIODevice::ReadOnly);
        length_ = opened_ ? file_.size() : -1;
    }
    bool opened() const { return opened_; }
    int read(unsigned char* buffer, int size) override {
        if (!buffer || size <= 0) return 0;
        std::lock_guard<std::mutex> lock(mutex_);
        if (cancelled_ || !opened_) return -1;
        const qint64 got = file_.read(reinterpret_cast<char*>(buffer), size);
        if (got < 0) return -1;
        return static_cast<int>(got);
    }
    std::int64_t seek(std::int64_t offset, int whence) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!opened_) return -1;
        if (whence == kSeekSize) return length_;
        if (whence == SEEK_END && length_ < 0) return -1;
        if (!file_.seek(whenceBase(whence) + offset)) return -1;
        return file_.pos();
    }
    std::int64_t size() const override {
        std::lock_guard<std::mutex> lock(mutex_);
        return length_;
    }
    void cancel() override {
        std::lock_guard<std::mutex> lock(mutex_);
        cancelled_ = true;
    }
    bool failed() const override {
        std::lock_guard<std::mutex> lock(mutex_);
        return !opened_;
    }
private:
    qint64 whenceBase(int whence) const {
        if (whence == SEEK_CUR) return file_.pos();
        if (whence == SEEK_END) return length_;
        return 0;
    }
    QFile file_;
    bool opened_{false};
    bool cancelled_{false};
    qint64 length_{-1};
    mutable std::mutex mutex_;
};

std::shared_ptr<ByteSource> makeCloudStream(const NetworkLocation& location,
    const QString& password, const RemoteEntry& entry, qint64 bufferBytes, QString* error) {
    if (location.protocol == QStringLiteral("smb")) {
        auto file = std::make_shared<SmbFileByteSource>(smbFullPath(location, entry.path));
        if (!file->opened()) {
            if (error) *error = QStringLiteral("The shared file could not be opened.");
            return {};
        }
        return file;
    }
    if (location.protocol != QStringLiteral("webdav")) {
        if (error) *error = QStringLiteral("Unsupported network protocol.");
        return {};
    }
    if (localToken(password)) return std::make_shared<ProbeByteSource>(location,password,entry,nullptr);
    const QUrl url = webDavUrl(location.address, entry.path, false);
    if (!url.isValid() || url.host().isEmpty()) {
        if (error) *error = QStringLiteral("The WebDAV address is not valid.");
        return {};
    }
    RemoteStreamSource::Limits limits;
    limits.buffer_bytes = std::clamp<qint64>(bufferBytes, 256 * 1024, 128LL << 20);
    limits.allowed_hosts = QStringList{url.host()};
    limits.require_https = url.scheme() == QStringLiteral("https");
    limits.allow_custom_port = true;
    limits.authorization = basicAuthHeader(location.username, password);
    limits.allow_self_signed = location.allowSelfSigned;
    limits.expected_size = entry.size > 0 ? entry.size : -1;
    limits.expected_validator = entry.version.startsWith('"') ? entry.version : QByteArray();
    limits.stall_timeout_ms = 20000;
    limits.max_retries = 3;
    auto source = std::make_shared<RemoteStreamSource>(url, limits);
    source->start();
    return source;
}
} // namespace

CloudStream openCloudStream(const NetworkLocation& location, const QString& password,
    const RemoteEntry& entry, const qint64 bufferBytes) {
    CloudStream result;
    if (entry.directory || entry.path.isEmpty()) {
        result.error = QStringLiteral("Not a file.");
        return result;
    }
    result.source = makeCloudStream(location, password, entry, bufferBytes, &result.error);
    return result;
}

} // namespace videovault::app
