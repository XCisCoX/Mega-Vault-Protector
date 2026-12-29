#include "videovault/app/network_directories.hpp"

#include "videovault/app/icons.hpp"
#include "videovault/app/proxy_settings.hpp"

#include "videovault/app/glass.hpp"

#include <QGridLayout>
#include <QResizeEvent>
#include <QShortcut>
#include <QStackedLayout>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPalette>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QStyle>
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>
#include <QXmlStreamReader>
#include <QtConcurrent/QtConcurrentRun>

#ifndef Q_OS_WIN
#include <QEventLoop>
#include <QSslError>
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
#include <winnetwk.h>
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "mpr.lib")
#endif

namespace videovault::app {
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
    bool inResponse = false;
    bool isDirectory = false;
    QString href;
    QString displayName;
    QString lengthText;
    QString modifiedText;
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement()) {
            const QString name = xml.name().toString();
            if (name == QStringLiteral("response")) {
                inResponse = true;
                isDirectory = false;
                href.clear();
                displayName.clear();
                lengthText.clear();
                modifiedText.clear();
            } else if (inResponse) {
                if (name == QStringLiteral("collection")) {
                    isDirectory = true;
                } else if (name == QStringLiteral("href") && href.isEmpty()) {
                    href = xml.readElementText();
                } else if (name == QStringLiteral("displayname")) {
                    displayName = xml.readElementText();
                } else if (name == QStringLiteral("getcontentlength")) {
                    lengthText = xml.readElementText();
                } else if (name == QStringLiteral("getlastmodified")) {
                    modifiedText = xml.readElementText();
                }
            }
        } else if (xml.isEndElement() && xml.name().toString() == QStringLiteral("response")) {
            if (!inResponse) continue;
            inResponse = false;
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

QIcon iconForEntry(const bool directory) {
    if (directory) return QIcon(QStringLiteral(":/arke/folder-color.png"));
    return QIcon(QStringLiteral(":/arke/place-documents.png"));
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
    case 12038: return QStringLiteral("The server's certificate isn't trusted. Enable self-signed certificates for this location if you trust it.");
    default: return QStringLiteral("The WebDAV request failed (Windows error %1).").arg(code);
    }
}

DWORD readWinHttpResponse(HINTERNET request, QByteArray* body, QFile* file, const qint64 limit,
                          QString* error) {
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request, &available)) {
            if (error) *error = winHttpErrorText(GetLastError());
            return GetLastError();
        }
        if (available == 0) return 0;
        QByteArray chunk(static_cast<int>(available), '\0');
        DWORD read = 0;
        if (!WinHttpReadData(request, chunk.data(), available, &read)) {
            if (error) *error = winHttpErrorText(GetLastError());
            return GetLastError();
        }
        chunk.resize(static_cast<int>(read));
        if (file != nullptr) {
            if (file->write(chunk) != chunk.size()) {
                if (error) *error = QStringLiteral("Could not write the downloaded file.");
                return ERROR_WRITE_FAULT;
            }
        } else if (body != nullptr) {
            if (body->size() + chunk.size() > limit) {
                if (error) *error = QStringLiteral("The server listing is too large.");
                return ERROR_BUFFER_OVERFLOW;
            }
            body->append(chunk);
        }
    }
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
    if (allowSelfSigned && scheme == QStringLiteral("https")) {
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
        "<d:propfind xmlns:d=\"DAV:\"><d:prop><d:displayname/><d:resourcetype/>"
        "<d:getcontentlength/><d:getlastmodified/></d:prop></d:propfind>";
    auto* reply = manager.sendCustomRequest(request, QByteArrayLiteral("PROPFIND"), body);
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(&manager, &QNetworkAccessManager::sslErrors, &loop,
        [reply, allow = location.allowSelfSigned](QNetworkReply*, const QList<QSslError>&) {
            if (allow) reply->ignoreSslErrors();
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
                             const QString& password, const QString& destination) {
    RemoteTransfer result;
    const QUrl url = webDavUrl(location.address, remotePath, false);
    if (!url.isValid()) {
        result.error = QStringLiteral("The WebDAV address is not valid.");
        return result;
    }
    QDir().mkpath(QFileInfo(destination).absolutePath());
    QFile file(destination);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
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
    QEventLoop loop;
    QObject::connect(&manager, &QNetworkAccessManager::sslErrors, &loop,
        [reply, allow = location.allowSelfSigned](QNetworkReply*, const QList<QSslError>&) {
            if (allow) reply->ignoreSslErrors();
        });
    QObject::connect(reply, &QNetworkReply::readyRead, &loop, [&] {
        const QByteArray chunk = reply->readAll();
        if (file.write(chunk) != chunk.size()) {
            writeFailed = true;
            reply->abort();
        }
    });
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QString networkError = reply->error() != QNetworkReply::NoError
        ? reply->errorString() : QString();
    const QByteArray tail = reply->readAll();
    if (!tail.isEmpty() && file.write(tail) != tail.size()) writeFailed = true;
    reply->deleteLater();
    file.close();
    if (writeFailed) {
        QFile::remove(destination);
        result.error = QStringLiteral("Could not write the downloaded file.");
        return result;
    }
    if (status == 401 || status == 403) {
        QFile::remove(destination);
        result.authRequired = true;
        result.error = httpStatusError(status, nullptr);
        return result;
    }
    if (status != 200) {
        QFile::remove(destination);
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
        "<d:propfind xmlns:d=\"DAV:\"><d:prop><d:displayname/><d:resourcetype/>"
        "<d:getcontentlength/><d:getlastmodified/></d:prop></d:propfind>";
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
                              const QString& password, const QString& destination) {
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
    QDir().mkpath(QFileInfo(destination).absolutePath());
    QFile file(destination);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        result.error = QStringLiteral("Could not write %1.").arg(destination);
        return result;
    }
    DWORD readError = readWinHttpResponse(request.value, nullptr, &file, 0, &error);
    file.close();
    if (readError != 0) {
        QFile::remove(destination);
        result.error = error.isEmpty() ? QStringLiteral("The download failed.") : error;
        return result;
    }
    result.ok = true;
    return result;
}
#endif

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
        const auto infos = dir.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot,
            QDir::DirsFirst | QDir::Name | QDir::IgnoreCase);
        for (const auto& info : infos) {
            RemoteEntry entry;
            entry.name = info.fileName();
            entry.path = path.isEmpty() ? entry.name : path + QLatin1Char('/') + entry.name;
            entry.directory = info.isDir();
            entry.size = entry.directory ? 0 : info.size();
            entry.modified = info.lastModified();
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

// ---------------------------------------------------------------------------
// Dialog
// ---------------------------------------------------------------------------

NetworkLocationDialog::NetworkLocationDialog(const Mode mode, const NetworkLocation& initial,
    const QString& password, QWidget* parent)
    : QDialog(parent), mode_(mode), initial_(initial) {
    setObjectName(QStringLiteral("networkDialog"));
    setWindowTitle(mode == Mode::Add ? QStringLiteral("Add network location")
        : mode == Mode::Edit ? QStringLiteral("Edit network location")
        : QStringLiteral("Sign in"));
    setModal(true);
    setMinimumWidth(460);
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(18, 16, 18, 16);
    outer->setSpacing(10);

    auto* intro = new QLabel(mode == Mode::SignIn
        ? QStringLiteral("Enter the user name and password for %1.").arg(initial.name)
        : QStringLiteral("Browse a WebDAV server over HTTPS, or a shared folder (SMB) on Windows."), this);
    intro->setTextFormat(Qt::PlainText);
    intro->setWordWrap(true);
    intro->setProperty("secondary", true);
    intro->setForegroundRole(QPalette::PlaceholderText);
    outer->addWidget(intro);

    auto* form = new QFormLayout;
    form->setSpacing(8);
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);

    protocol_ = new QComboBox(this);
    protocol_->setObjectName(QStringLiteral("networkProtocol"));
    protocol_->addItem(QStringLiteral("WebDAV (HTTPS)"), QStringLiteral("webdav"));
#ifdef Q_OS_WIN
    protocol_->addItem(QStringLiteral("Shared folder (SMB)"), QStringLiteral("smb"));
#endif
    const int protocolIndex = protocol_->findData(initial.protocol.isEmpty()
        ? QStringLiteral("webdav") : initial.protocol);
    protocol_->setCurrentIndex(protocolIndex < 0 ? 0 : protocolIndex);
    if (mode_ != Mode::SignIn) form->addRow(QStringLiteral("Connection type"), protocol_);

    QString server;
    QString folder;
    if (!initial.address.isEmpty()) {
        splitLocationAddress(initial.protocol.isEmpty() ? QStringLiteral("webdav") : initial.protocol,
            initial.address, &server, &folder);
    }

    name_ = new QLineEdit(initial.name, this);
    name_->setObjectName(QStringLiteral("networkName"));
    name_->setPlaceholderText(QStringLiteral("Optional name"));
    name_->setAccessibleName(QStringLiteral("Location name"));
    if (mode_ != Mode::SignIn) form->addRow(QStringLiteral("Name"), name_);

    address_ = new QLineEdit(server, this);
    address_->setObjectName(QStringLiteral("networkAddress"));
    address_->setAccessibleName(QStringLiteral("Server address"));
    if (mode_ != Mode::SignIn) form->addRow(QStringLiteral("Server"), address_);

    folder_ = new QLineEdit(folder, this);
    folder_->setObjectName(QStringLiteral("networkFolder"));
    folder_->setAccessibleName(QStringLiteral("Folder on the server"));
    if (mode_ != Mode::SignIn) form->addRow(QStringLiteral("Folder"), folder_);

    username_ = new QLineEdit(initial.username, this);
    username_->setObjectName(QStringLiteral("networkUsername"));
    username_->setPlaceholderText(QStringLiteral("User name"));
    username_->setAccessibleName(QStringLiteral("User name"));
    form->addRow(QStringLiteral("User name"), username_);

    password_ = new QLineEdit(password, this);
    password_->setObjectName(QStringLiteral("networkPassword"));
    password_->setEchoMode(QLineEdit::Password);
    password_->setPlaceholderText(QStringLiteral("Password"));
    password_->setAccessibleName(QStringLiteral("Password"));
    form->addRow(QStringLiteral("Password"), password_);

    allowSelfSigned_ = new QCheckBox(QStringLiteral("Allow self-signed certificate for this server"), this);
    allowSelfSigned_->setObjectName(QStringLiteral("networkSelfSigned"));
    allowSelfSigned_->setChecked(initial.allowSelfSigned);
    allowSelfSigned_->setToolTip(QStringLiteral(
        "Skip certificate authority and host-name checks for this location only. Enable only if you trust the server."));
    if (mode_ != Mode::SignIn) form->addRow(QString(), allowSelfSigned_);

    remember_ = new QCheckBox(QStringLiteral("Remember my credentials (kept by the OS credential store)"), this);
    remember_->setObjectName(QStringLiteral("networkRemember"));
    remember_->setChecked(initial.remember);
    form->addRow(QString(), remember_);
    outer->addLayout(form);

    error_ = new QLabel(this);
    error_->setObjectName(QStringLiteral("networkError"));
    error_->setWordWrap(true);
    error_->setStyleSheet(QStringLiteral("QLabel#networkError { color: palette(text); font-weight:600; background:transparent; }"));
    error_->hide();
    outer->addWidget(error_);

    auto* buttons = new QHBoxLayout;
    buttons->addStretch();
    auto* cancel = new QPushButton(QStringLiteral("Cancel"), this);
    cancel->setObjectName(QStringLiteral("networkCancel"));
    auto* connectButton = new QPushButton(mode == Mode::Add ? QStringLiteral("Connect")
        : mode == Mode::Edit ? QStringLiteral("Save") : QStringLiteral("Sign in"), this);
    connectButton->setObjectName(QStringLiteral("networkConnect"));
    connectButton->setProperty("primary", true);
    buttons->addWidget(cancel);
    buttons->addWidget(connectButton);
    outer->addLayout(buttons);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(connectButton, &QPushButton::clicked, this, [this] { accept(); });
    connect(address_, &QLineEdit::returnPressed, this, [this] { accept(); });
    connect(password_, &QLineEdit::returnPressed, this, [this] { accept(); });
    connect(protocol_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
        syncProtocolFields();
    });
    syncProtocolFields();
    if (mode_ == Mode::SignIn) {
        // Children omitted from the form would otherwise appear at (0, 0) on show.
        protocol_->hide();
        name_->hide();
        address_->hide();
        folder_->hide();
        username_->setFocus();
        username_->selectAll();
    } else {
        name_->setFocus();
        name_->selectAll();
    }
}

void NetworkLocationDialog::syncProtocolFields() {
    const QString protocol = protocol_ != nullptr ? protocol_->currentData().toString()
                                                  : initial_.protocol;
    const bool webdav = protocol.isEmpty() || protocol == QStringLiteral("webdav");
    if (address_ != nullptr) {
        address_->setPlaceholderText(webdav ? QStringLiteral("https://server:8443/dav")
                                            : QStringLiteral("\\\\server\\share"));
    }
    if (folder_ != nullptr) {
        folder_->setPlaceholderText(webdav ? QStringLiteral("Optional folder path")
                                           : QStringLiteral("Optional subfolder"));
    }
    if (allowSelfSigned_ != nullptr) {
        allowSelfSigned_->setVisible(webdav && mode_ != Mode::SignIn);
    }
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
    if (mode_ == Mode::SignIn) {
        result_ = initial_;
        result_.username = username_ != nullptr ? username_->text().trimmed() : initial_.username;
        result_.remember = remember_ != nullptr && remember_->isChecked();
        passwordValue_ = password_ != nullptr ? password_->text() : QString();
        QDialog::accept();
        return;
    }
    const QString protocol = protocol_ != nullptr ? protocol_->currentData().toString()
                                                  : QStringLiteral("webdav");
    if (protocol == QStringLiteral("smb")) {
#ifndef Q_OS_WIN
        fail(QStringLiteral("Shared folders (SMB) are available on Windows only."));
        return;
#endif
    }
    QString error;
    QString address;
    if (protocol == QStringLiteral("webdav")) {
        address = normalizeWebDavAddress(address_ != nullptr ? address_->text() : QString(),
            folder_ != nullptr ? folder_->text() : QString(), &error);
    } else {
        address = normalizeSmbAddress(address_ != nullptr ? address_->text() : QString(),
            folder_ != nullptr ? folder_->text() : QString(), &error);
    }
    if (address.isEmpty()) {
        fail(error.isEmpty() ? QStringLiteral("Enter a server address.") : error);
        return;
    }
    result_ = NetworkLocation();
    result_.id = initial_.id.isEmpty()
        ? QUuid::createUuid().toString(QUuid::WithoutBraces) : initial_.id;
    result_.protocol = protocol;
    result_.address = address;
    result_.username = username_ != nullptr ? username_->text().trimmed() : QString();
    result_.remember = remember_ != nullptr && remember_->isChecked();
    result_.allowSelfSigned = protocol == QStringLiteral("webdav")
        && allowSelfSigned_ != nullptr && allowSelfSigned_->isChecked();
    result_.name = name_ != nullptr ? name_->text().trimmed() : QString();
    if (result_.name.isEmpty()) result_.name = defaultLocationName(result_);
    passwordValue_ = password_ != nullptr ? password_->text() : QString();
    QDialog::accept();
}

// ---------------------------------------------------------------------------
// Left-pane Network panel
// ---------------------------------------------------------------------------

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
    add->setAccessibleName(QStringLiteral("Add network location"));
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

    list_ = new QListWidget(this);
    list_->setObjectName(QStringLiteral("networkList"));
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
    connect(list_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        if (item == nullptr) return;
        const QString id = item->data(Qt::UserRole).toString();
        for (const auto& location : loadNetworkLocations()) {
            if (location.id == id) {
                emit locationChosen(location);
                return;
            }
        }
    });
    connect(list_, &QWidget::customContextMenuRequested, this, [this](const QPoint& position) {
        showContextMenu(position);
    });
    reload();
}

void NetworkPanel::reload() {
    if (list_ == nullptr) return;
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
        item->setToolTip(tip);
    }
    const bool empty = locations.isEmpty();
    empty_->setVisible(empty);
    list_->setVisible(!empty);
    const int rows = std::min(5, static_cast<int>(locations.size()));
    list_->setFixedHeight(empty ? 0 : rows * 32 + 4);
}

void NetworkPanel::addLocation() {
    NetworkLocationDialog dialog(NetworkLocationDialog::Mode::Add, NetworkLocation{}, {}, this);
    if (dialog.exec() != QDialog::Accepted) return;
    const auto location = dialog.location();
    auto locations = loadNetworkLocations();
    locations.append(location);
    QString error;
    if (!saveNetworkLocations(locations, &error)) {
        QMessageBox::warning(this, QStringLiteral("Network location"), error);
        return;
    }
    setNetworkSessionPassword(location.id, dialog.password());
    reload();
    emit locationChosen(location);
}

void NetworkPanel::editLocation(const NetworkLocation& location) {
    QString existingPassword;
    lookupNetworkPassword(location, &existingPassword);
    NetworkLocationDialog dialog(NetworkLocationDialog::Mode::Edit, location, existingPassword, this);
    if (dialog.exec() != QDialog::Accepted) return;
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
        QMessageBox::warning(this, QStringLiteral("Network location"), error);
        return;
    }
    if (!dialog.password().isEmpty()) {
        setNetworkSessionPassword(edited.id, dialog.password());
    }
    reload();
}

void NetworkPanel::removeLocation(const NetworkLocation& location) {
    const auto answer = QMessageBox::question(this, QStringLiteral("Remove network location"),
        QStringLiteral("Remove \"%1\" from the list? Saved credentials for it are forgotten.")
            .arg(location.name));
    if (answer != QMessageBox::Yes) return;
    auto locations = loadNetworkLocations();
    for (int i = locations.size() - 1; i >= 0; --i) {
        if (locations.at(i).id == location.id) locations.removeAt(i);
    }
    saveNetworkLocations(locations);
    forgetNetworkCredential(location.id);
    reload();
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
    QAction* edit = menu.addAction(QStringLiteral("Edit…"));
    QAction* remove = menu.addAction(QStringLiteral("Remove"));
    QAction* chosen = menu.exec(list_->mapToGlobal(position));
    if (chosen == edit) editLocation(location);
    else if (chosen == remove) removeLocation(location);
}

// ---------------------------------------------------------------------------
// Remote directory browser
// ---------------------------------------------------------------------------

NetworkBrowser::NetworkBrowser(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("networkBrowser"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(QStringLiteral(
        "QWidget#networkBrowser { background: palette(window); }"
        "QLabel { background: transparent; color: palette(text); }"
        "QLabel#networkPath, QLabel#networkMessage { font: 600 15px 'Segoe UI'; }"
        "QLabel#networkStatus, QLabel#networkHint { font: 12px 'Segoe UI'; }"
        "QLabel#networkStatus[problem=true] { font-weight: 600; }"
        "QTreeWidget#networkFiles { background: palette(base); color: palette(text); border: none;"
        " selection-background-color: palette(highlight); selection-color: palette(highlighted-text); }"
        "QTreeWidget#networkFiles::item { padding: 3px 6px; min-height: 30px; border: 1px solid transparent; }"
        "QTreeWidget#networkFiles::item:hover:!selected { background: rgba(130,130,140,28); }"
        "QTreeWidget#networkFiles::item:selected { background: palette(highlight); color: palette(highlighted-text); }"
        "QHeaderView::section { background: palette(window); color: palette(text);"
        " border: none; border-bottom: 1px solid rgba(135,135,145,54); padding: 8px; font: 600 12px 'Segoe UI'; }"));

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    auto* bar = new FrostedBar(FrostedBar::Band::Top, this);
    auto* grid = new QGridLayout(bar);
    grid->setContentsMargins(12, 10, 12, 10);
    grid->setSpacing(8);
    grid->setColumnStretch(0, 1);
    outer->addWidget(bar);
    commands_ = new QWidget(bar);
    auto* top = new QHBoxLayout(commands_);
    top->setContentsMargins(0, 0, 0, 0);
    actions_ = new QWidget(bar);
    auto* actions = new QHBoxLayout(actions_);
    actions->setContentsMargins(0, 0, 0, 0);
    actions->setSpacing(8);
    grid->addWidget(commands_, 0, 0);
    grid->addWidget(actions_, 0, 1);

    auto makeButton = [this](const QString& text, const QString& icon, const QString& tip) {
        auto* button = new QPushButton(text, this);
        if (!icon.isEmpty()) icons::apply(button, icon, icons::Tone::Normal);
        button->setIconSize(QSize(16, 16));
        button->setToolTip(tip);
        button->setAccessibleName(text.isEmpty() ? tip : text);
        button->setCursor(Qt::PointingHandCursor);
        button->setFocusPolicy(Qt::StrongFocus);
        button->setFixedHeight(34);
        button->setStyleSheet(QStringLiteral(
            "QPushButton { padding: 0 10px; border-radius: 7px; font: 600 12px 'Segoe UI';"
            " background: rgba(132,132,142,24); border: 1px solid rgba(132,132,142,64); color: palette(text); }"
            "QPushButton[nav=true] { padding: 0; background: transparent; border-color: transparent; }"
            "QPushButton:hover { background: rgba(132,132,142,48); }"
            "QPushButton#networkImport:enabled { color: palette(highlighted-text); background: palette(highlight); }"
            "QPushButton#networkImport:hover { border-color: palette(highlighted-text); }"
            "QPushButton:pressed { background: palette(mid); }"
            "QPushButton:focus { border-color: palette(text); }"
            "QPushButton:disabled { color: palette(text); background: rgba(132,132,142,14); }"
            "QPushButton[nav=true]:disabled { background: transparent; }"));
        if (text.isEmpty()) button->setProperty("nav", true);
        return button;
    };
    back_ = makeButton({}, QStringLiteral("arrow-left"), tr("Back to library (Alt+Left)"));
    back_->setObjectName(QStringLiteral("networkBack"));
    back_->setFixedSize(34, 34);
    up_ = makeButton(QString(), QStringLiteral("arrow-up"), QStringLiteral("Up one folder"));
    up_->setObjectName(QStringLiteral("networkUp"));
    up_->setFixedSize(32, 32);
    up_->setIconSize(QSize(18, 18));
    refresh_ = makeButton(QString(), QStringLiteral("refresh-cw"), QStringLiteral("Refresh (F5)"));
    refresh_->setObjectName(QStringLiteral("networkRefresh"));
    refresh_->setFixedSize(32, 32);
    refresh_->setIconSize(QSize(18, 18));
    pathLabel_ = new QLabel(this);
    pathLabel_->setObjectName(QStringLiteral("networkPath"));
    pathLabel_->setTextFormat(Qt::PlainText);
    pathLabel_->setMinimumWidth(0);
    pathLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    importButton_ = makeButton(QStringLiteral("Import to vault"), QStringLiteral("folder-plus"),
        QStringLiteral("Download this file and import it into the open vault folder"));
    importButton_->setObjectName(QStringLiteral("networkImport"));
    saveButton_ = makeButton(QStringLiteral("Save as…"), QStringLiteral("download"),
        QStringLiteral("Download this file to your computer"));
    saveButton_->setObjectName(QStringLiteral("networkSave"));
    busy_ = new QProgressBar(this);
    busy_->setRange(0, 0);
    busy_->setObjectName(QStringLiteral("networkBusy"));
    busy_->setFixedWidth(64);
    busy_->setFixedHeight(6);
    busy_->setTextVisible(false);
    busy_->hide();

    top->setSpacing(4);
    auto* pane = makeButton({}, QStringLiteral("arke/sidebar"), tr("Toggle folder pane"));
    pane->setFixedSize(32, 32);
    pane->setObjectName(QStringLiteral("networkSidebar"));
    connect(pane, &QPushButton::clicked, this, &NetworkBrowser::togglePaneRequested);
    top->addWidget(pane);
    top->addWidget(back_);
    top->addWidget(up_);
    top->addWidget(refresh_);
    top->addSpacing(8);
    top->addWidget(pathLabel_, 1);
    actions->addWidget(importButton_);
    actions->addWidget(saveButton_);
    auto* body = new QWidget(this);
    body->setAutoFillBackground(true);
    body->setBackgroundRole(QPalette::Base);
    auto* stack = new QStackedLayout(body);
    outer->addWidget(body, 1);
    list_ = new QTreeWidget(body);
    list_->setObjectName(QStringLiteral("networkFiles"));
    list_->setAccessibleName(QStringLiteral("Network files"));
    list_->setColumnCount(3);
    list_->setHeaderLabels({QStringLiteral("Name"), QStringLiteral("Size"), QStringLiteral("Modified")});
    list_->setRootIsDecorated(false);
    list_->setUniformRowHeights(true);
    list_->setMouseTracking(true);
    list_->setTextElideMode(Qt::ElideMiddle);
    list_->setSelectionBehavior(QAbstractItemView::SelectRows);
    list_->header()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    list_->setSelectionMode(QAbstractItemView::SingleSelection);
    list_->setIconSize(QSize(18, 18));
    list_->setContextMenuPolicy(Qt::NoContextMenu);
    list_->header()->setStretchLastSection(false);
    list_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    list_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    list_->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    stack->addWidget(list_);
    auto* empty = new QWidget(body);
    auto* center = new QVBoxLayout(empty);
    center->setContentsMargins(18, 12, 18, 12);
    center->setSpacing(8);
    center->addStretch();
    auto* mark = new QLabel(empty);
    mark->setPixmap(iconForEntry(true).pixmap(48, 48));
    center->addWidget(mark, 0, Qt::AlignHCenter);
    message_ = new QLabel(empty);
    message_->setObjectName(QStringLiteral("networkMessage"));
    hint_ = new QLabel(empty);
    hint_->setObjectName(QStringLiteral("networkHint"));
    for (auto* label : {message_, hint_}) {
        label->setAlignment(Qt::AlignCenter);
        label->setWordWrap(true);
        label->setTextFormat(Qt::PlainText);
        center->addWidget(label);
    }
    center->addStretch();
    stack->addWidget(empty);
    auto* foot = new FrostedBar(FrostedBar::Band::Bottom, this);
    auto* footer = new QHBoxLayout(foot);
    footer->setContentsMargins(16, 7, 16, 7);
    outer->addWidget(foot);

    status_ = new QLabel(this);
    status_->setObjectName(QStringLiteral("networkStatus"));
    status_->setTextFormat(Qt::PlainText);
    status_->setWordWrap(true);
    footer->addWidget(status_, 1);
    footer->addWidget(busy_);
    setFocusProxy(list_);
    auto bind = [this](QKeySequence key, QPushButton* button) {
        auto* shortcut = new QShortcut(key, this, nullptr, nullptr, Qt::WidgetWithChildrenShortcut);
        connect(shortcut, &QShortcut::activated, button, &QPushButton::click);
    };
    bind(Qt::Key_F5, refresh_);
    bind(Qt::ALT | Qt::Key_Left, back_);
    bind(Qt::ALT | Qt::Key_Up, up_);
    bind(Qt::Key_Backspace, up_);

    connect(back_, &QPushButton::clicked, this, &NetworkBrowser::backRequested);
    connect(up_, &QPushButton::clicked, this, [this] {
        if (listing_ || transferring_ || currentPath_.isEmpty()) return;
        QString parent = currentPath_;
        const int slash = parent.lastIndexOf('/');
        parent = slash < 0 ? QString() : parent.left(slash);
        beginList(parent);
    });
    connect(refresh_, &QPushButton::clicked, this, [this] {
        if (!listing_ && !transferring_) beginList(currentPath_);
    });
    connect(list_, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item, int) {
        if (item == nullptr || listing_ || transferring_) return;
        const RemoteEntry entry = entryFor(item);
        if (entry.directory) beginList(entry.path);
        else startTransfer(TransferKind::Open, &entry);
    });
    connect(list_, &QTreeWidget::itemSelectionChanged, this, [this] { updateActions(); });
    connect(importButton_, &QPushButton::clicked, this, [this] {
        if (list_ == nullptr || list_->selectedItems().isEmpty()) return;
        const RemoteEntry entry = entryFor(list_->selectedItems().constFirst());
        if (!entry.directory) startTransfer(TransferKind::Import, &entry);
    });
    connect(saveButton_, &QPushButton::clicked, this, [this] {
        if (list_ == nullptr || list_->selectedItems().isEmpty()) return;
        const RemoteEntry entry = entryFor(list_->selectedItems().constFirst());
        if (!entry.directory) startTransfer(TransferKind::Save, &entry);
    });
    updateActions();
}

void NetworkBrowser::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    const int available = event->size().width();
    auto* grid = static_cast<QGridLayout*>(commands_->parentWidget()->layout());
    const bool wrap = available < actions_->sizeHint().width() + 410;
    int row, column, rows, columns;
    grid->getItemPosition(grid->indexOf(actions_), &row, &column, &rows, &columns);
    if ((row == 1) != wrap) {
        grid->removeWidget(commands_);
        grid->removeWidget(actions_);
        grid->addWidget(commands_, 0, 0, 1, wrap ? 2 : 1);
        grid->addWidget(actions_, wrap ? 1 : 0, wrap ? 0 : 1, 1, wrap ? 2 : 1, Qt::AlignRight);
    }
    list_->setColumnHidden(2, available < 520);
    list_->setColumnHidden(1, available < 345);
    grid->activate();
    commands_->layout()->activate();
    updatePath();
}

void NetworkBrowser::updatePath() {
    QString path = locationLabel_;
    if (!currentPath_.isEmpty())
        path += QStringLiteral("   /   ") + QString(currentPath_).replace('/', QStringLiteral("   /   "));
    pathLabel_->setToolTip(path);
    pathLabel_->setAccessibleName(path);
    pathLabel_->setText(pathLabel_->fontMetrics().elidedText(path, Qt::ElideMiddle, pathLabel_->width()));
}

void NetworkBrowser::clear() {
    ++listGeneration_;
    listing_ = false;
    transferring_ = false;
    location_ = NetworkLocation();
    password_.clear();
    currentPath_.clear();
    locationLabel_.clear();
    transferDestination_.clear();
    transferName_.clear();
    if (list_ != nullptr) list_->clear();
    if (pathLabel_ != nullptr) {
        pathLabel_->clear();
        pathLabel_->setToolTip(QString());
    }
    if (status_ != nullptr) status_->clear();
    if (busy_ != nullptr) busy_->hide();
    updateActions();
}

void NetworkBrowser::setLocation(const NetworkLocation& location, const QString& password) {
    location_ = location;
    password_ = password;
    locationLabel_ = defaultLocationName(location);
    currentPath_.clear();
    transferDestination_.clear();
    transferName_.clear();
    transferring_ = false;
    beginList(QString());
    list_->setFocus(Qt::OtherFocusReason);
}

void NetworkBrowser::beginList(const QString& path) {
    if (location_.id.isEmpty()) return;
    ++listGeneration_;
    const int generation = listGeneration_;
    currentPath_ = path;
    updatePath();
    // Enter and double-click still need the activated item until Qt returns.
    // Hide the old rows while loading and replace them when the reply arrives.
    listing_ = true;
    if (busy_ != nullptr) busy_->show();
    if (isVisible()) back_->setFocus(Qt::OtherFocusReason);
    setStatus(QStringLiteral("Loading…"));
    updateActions();
    auto* watcher = new QFutureWatcher<RemoteListing>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, generation] {
        const RemoteListing result = watcher->result();
        watcher->deleteLater();
        if (generation != listGeneration_) return;
        listing_ = false;
        if (busy_ != nullptr) busy_->hide();
        if (!result.error.isEmpty()) {
            list_->clear();
            setStatus(result.error, true);
            updateActions();
            if (result.authRequired) emit signInRequested();
            return;
        }
        populate(result);
    });
    const auto location = location_;
    const auto password = password_;
    watcher->setFuture(QtConcurrent::run([location, password, path] {
        return listRemoteDirectory(location, path, password);
    }));
}

void NetworkBrowser::populate(const RemoteListing& listing) {
    currentPath_ = listing.path;
    if (list_ != nullptr) {
        list_->clear();
        for (const auto& entry : listing.entries) {
            auto* item = new QTreeWidgetItem(list_);
            item->setText(0, entry.name);
            item->setIcon(0, iconForEntry(entry.directory));
            item->setText(1, entry.directory ? QStringLiteral("Folder")
                                             : QLocale().formattedDataSize(entry.size));
            item->setText(2, entry.modified.isValid()
                ? QLocale().toString(entry.modified.toLocalTime(), QLocale::ShortFormat) : QString());
            item->setToolTip(0, entry.name);
            item->setData(0, Qt::UserRole, entry.path);
            item->setData(0, Qt::UserRole + 1, entry.directory);
            item->setData(0, Qt::UserRole + 2, entry.size);
            item->setData(0, Qt::UserRole + 3, entry.modified);
        }
    }
    updatePath();
    const int count = listing.entries.size();
    setStatus(count == 1 ? tr("1 item") : tr("%1 items").arg(count));
    updateActions();
    if (isVisible() && back_->hasFocus()) {
        if (!listing.entries.isEmpty()) list_->setFocus(Qt::OtherFocusReason);
        else if (up_->isEnabled()) up_->setFocus(Qt::OtherFocusReason);
    }
    emit connected();
}

void NetworkBrowser::startTransfer(const TransferKind kind, const RemoteEntry* entry) {
    if (entry == nullptr || entry->directory || transferring_ || listing_) return;
    QString destination;
    if (kind == TransferKind::Save) {
        destination = QFileDialog::getSaveFileName(this, QStringLiteral("Save file"), entry->name);
        if (destination.isEmpty()) return;
    } else {
        QString base = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
        if (base.isEmpty()) base = QDir::tempPath();
        const QString dir = QDir(base).filePath(QStringLiteral("network/") + location_.id);
        if (!QDir().mkpath(dir)) {
            setStatus(QStringLiteral("Could not create the download cache."), true);
            return;
        }
        QString name = QFileInfo(entry->name).fileName();
        if (name.isEmpty()) name = QStringLiteral("download");
        destination = QDir(dir).filePath(name);
    }
    transferring_ = true;
    transferKind_ = kind;
    transferDestination_ = destination;
    transferName_ = entry->name;
    if (busy_ != nullptr) busy_->show();
    setStatus(QStringLiteral("Downloading %1…").arg(entry->name));
    updateActions();
    const int generation = listGeneration_;
    auto* watcher = new QFutureWatcher<RemoteTransfer>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, generation] {
        const RemoteTransfer result = watcher->result();
        watcher->deleteLater();
        if (generation != listGeneration_) return;
        transferring_ = false;
        if (busy_ != nullptr) busy_->hide();
        if (!result.ok) {
            setStatus(result.error.isEmpty() ? QStringLiteral("Download failed.") : result.error, true);
            if (result.authRequired) emit signInRequested();
            updateActions();
            return;
        }
        finishTransfer(result);
    });
    const auto location = location_;
    const auto password = password_;
    const QString remotePath = entry->path;
    watcher->setFuture(QtConcurrent::run([location, password, remotePath, destination] {
        return downloadRemoteFile(location, remotePath, password, destination);
    }));
}

void NetworkBrowser::finishTransfer(const RemoteTransfer& transfer) {
    if (!transfer.ok) {
        setStatus(transfer.error, true);
        updateActions();
        return;
    }
    if (transferKind_ == TransferKind::Open) {
        setStatus(QStringLiteral("Opened %1").arg(transferName_));
        QDesktopServices::openUrl(QUrl::fromLocalFile(transferDestination_));
    } else if (transferKind_ == TransferKind::Import) {
        setStatus(QStringLiteral("Downloaded %1 for import").arg(transferName_));
        emit importRequested(transferDestination_);
    } else {
        setStatus(QStringLiteral("Saved to %1").arg(transferDestination_));
    }
    updateActions();
}

void NetworkBrowser::updateActions() {
    const bool busy = listing_ || transferring_;
    const bool selection = list_ != nullptr && !list_->selectedItems().isEmpty();
    RemoteEntry selected;
    if (selection) selected = entryFor(list_->selectedItems().constFirst());
    list_->setEnabled(!busy);
    const auto hint = busy ? tr("Wait for the current operation to finish") :
        !selection || selected.directory ? tr("Select a file first") : QString();
    importButton_->setToolTip(hint.isEmpty() ? tr("Download and import into the current vault folder") : hint);
    saveButton_->setToolTip(hint.isEmpty() ? tr("Download to your computer") : hint);
    if (back_ != nullptr) back_->setEnabled(true);
    if (up_ != nullptr) up_->setEnabled(!currentPath_.isEmpty() && !busy);
    if (refresh_ != nullptr) refresh_->setEnabled(!busy && !location_.id.isEmpty());
    if (importButton_ != nullptr) importButton_->setEnabled(selection && !selected.directory && !busy);
    if (saveButton_ != nullptr) saveButton_->setEnabled(selection && !selected.directory && !busy);
}

void NetworkBrowser::setStatus(const QString& text, const bool error) {
    if (status_ == nullptr) return;
    auto* stack = static_cast<QStackedLayout*>(list_->parentWidget()->layout());
    const bool empty = listing_ || list_->topLevelItemCount() == 0;
    stack->setCurrentIndex(empty ? 1 : 0);
    if (empty) {
        message_->setText(listing_ ? tr("Loading folder…") :
            error ? tr("Couldn’t open this folder") : tr("This folder is empty"));
        hint_->setText(listing_ ? QString() : error ? tr("Refresh to try again, or return to the library.")
            : tr("Files and folders added on the server will appear here."));
    }
    status_->setText(text);
    status_->setToolTip(text);
    status_->setProperty("problem", error);
    status_->style()->unpolish(status_);
    status_->style()->polish(status_);
}

RemoteEntry NetworkBrowser::entryFor(QTreeWidgetItem* item) const {
    RemoteEntry entry;
    if (item == nullptr) return entry;
    entry.name = item->text(0);
    entry.path = item->data(0, Qt::UserRole).toString();
    entry.directory = item->data(0, Qt::UserRole + 1).toBool();
    entry.size = item->data(0, Qt::UserRole + 2).toLongLong();
    entry.modified = item->data(0, Qt::UserRole + 3).toDateTime();
    return entry;
}

} // namespace videovault::app
