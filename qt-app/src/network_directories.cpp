#include "videovault/app/network_directories.hpp"

#include "videovault/app/icons.hpp"
#include "videovault/app/proxy_settings.hpp"


#include "videovault/core/vault.hpp"
#include <QPainter>
#include <QSet>
#include <QStyledItemDelegate>
#include <QTemporaryFile>
#include <cstring>
#include <QAction>
#include <QBuffer>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QApplication>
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
#include <QPushButton>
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
    qint64 used = -1, available = -1;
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
                used = available = -1;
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
                } else if (name == "manage" && xml.namespaceUri() == QStringLiteral("urn:mega-vault")) {
                    listing.canManage = xml.readElementText() == "trash-v1";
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
    case 12038: return QStringLiteral("The server's certificate isn't trusted. Enable self-signed certificates for this location if you trust it.");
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
        "<d:getcontentlength/><d:getlastmodified/><d:quota-used-bytes/><d:quota-available-bytes/></d:prop></d:propfind>";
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
                             const QString& password, const QString& destination,
                              QIODevice* sink = nullptr, QByteArray* version = nullptr) {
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
    QEventLoop loop;
    QObject::connect(&manager, &QNetworkAccessManager::sslErrors, &loop,
        [reply, allow = location.allowSelfSigned](QNetworkReply*, const QList<QSslError>&) {
            if (allow) reply->ignoreSslErrors();
        });
    QObject::connect(reply, &QNetworkReply::readyRead, &loop, [&] {
        const QByteArray chunk = reply->readAll();
        if ((sink ? sink : &file)->write(chunk) != chunk.size()) {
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
    if (!tail.isEmpty() && (sink ? sink : &file)->write(tail) != tail.size()) writeFailed = true;
    if (version) *version = reply->rawHeader("ETag");
    reply->deleteLater();
    file.close();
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
        "<d:propfind xmlns:d=\"DAV:\"><d:prop><d:displayname/><d:resourcetype/>"
        "<d:getcontentlength/><d:getlastmodified/><d:quota-used-bytes/><d:quota-available-bytes/></d:prop></d:propfind>";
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
                              QIODevice* sink = nullptr, QByteArray* version = nullptr) {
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
    DWORD readError = readWinHttpResponse(request.value, nullptr, sink ? sink : &file, 0, &error);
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
    setWindowTitle(mode == Mode::Add ? tr("Connect vault")
        : mode == Mode::Edit ? tr("Edit connected vault")
        : QStringLiteral("Sign in"));
    setModal(true);
    setMinimumWidth(460);
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(18, 16, 18, 16);
    outer->setSpacing(10);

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
    form->addRow(QStringLiteral("Password"), password_);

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
    connect(address_, &QLineEdit::returnPressed, this, [this] { username_->setFocus(); });
    connect(password_, &QLineEdit::returnPressed, this, [this] { accept(); });
    connect(username_, &QLineEdit::returnPressed, password_, [this] { password_->setFocus(); });
    if (mode_ == Mode::SignIn && !username_->text().isEmpty()) password_->setFocus();
    else address_->setFocus();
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
    if (sameServer) result_.name = initial_.name;
    if (result_.name.isEmpty()) result_.name = defaultLocationName(result_);
    passwordValue_ = password_->text();
    QDialog::accept();
}

// ---------------------------------------------------------------------------
// Left-pane Network panel
// ---------------------------------------------------------------------------

namespace {
class ShareDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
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

    list_ = new QListWidget(this);
    list_->setObjectName(QStringLiteral("networkList"));
    list_->setItemDelegate(new ShareDelegate(list_));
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
        item->setData(Qt::UserRole + 3, tip);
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
    emit locationsChanged();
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
    if (edited.address != location.address || edited.username != location.username)
        forgetNetworkCredential(location.id);
    setNetworkSessionPassword(edited.id, dialog.password());
    reload();
    emit locationsChanged();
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
    QString error;
    if (!saveNetworkLocations(locations, &error)) {
        QMessageBox::warning(this, tr("Network location"), error);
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
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, generation] {
        const RemoteListing result = watcher->result();
        watcher->deleteLater();
        if (generation != listGeneration_) return;
        listing_ = false;
        canManage_ = result.canManage;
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
                            bool trash = false, const QByteArray& expected = {}, QByteArray* revision = nullptr) {
    if (trash && location.protocol != "webdav") return {false, false, QObject::tr("Trash is unavailable.")};
    const bool directory = source.isEmpty() && !stream && !trash;
    if (location.protocol == "smb") {
        const auto target = QDir(QDir::fromNativeSeparators(location.address)).filePath(path);
        if (stream) {
            QTemporaryFile output(target + ".XXXXXX");
            if (!output.open()) return {false, false, output.errorString()};
            while (stream->pos() < stream->size()) {
                const auto bytes = stream->read(1024 * 1024);
                if (bytes.isEmpty() || output.write(bytes) != bytes.size())
                    return {false, false, QObject::tr("Copy failed for %1.").arg(path)};
            }
            if (output.flush() && output.rename(target)) {
                output.setAutoRemove(false);
                return {true};
            }
            return {false, false, output.errorString()};
        }
        if (directory ? QDir().mkdir(target) : QFile::copy(source, target)) return {true};
        return {false, false, QObject::tr("Cannot create %1. Check permissions and existing names.").arg(path)};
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
    while (remaining > 0) {
        const auto chunk = file.read(qMin<qint64>(remaining, 256 * 1024));
        if (chunk.isEmpty()) return {false, false, QObject::tr("Could not read the entire file.")};
        DWORD written = 0;
        if (!WinHttpWriteData(request.value, chunk.constData(), chunk.size(), &written) || written != chunk.size())
            return {false, false, winHttpErrorText(GetLastError())};
        remaining -= written;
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
    if (location.allowSelfSigned) reply->ignoreSslErrors();
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (revision) *revision = reply->rawHeader("ETag");
    if (!status) return {false, false, reply->errorString()};
#endif
#ifdef Q_OS_WIN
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
        for (const auto& part : parent.split('/', Qt::SkipEmptyParts)) {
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
        destination = QFileDialog::getSaveFileName(qobject_cast<QWidget*>(parent()), QStringLiteral("Save file"), entry.name);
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

} // namespace videovault::app
