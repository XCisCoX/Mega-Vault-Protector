#pragma once

#include <QHash>
#include <QMutex>
#include <QNetworkReply>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslError>
#include <QCryptographicHash>

namespace videovault::app {

class WebDavTrust {
public:
    static WebDavTrust& session() {
        static WebDavTrust trust;
        return trust;
    }

    void accept(const QUrl& url, const QByteArray& fingerprint) {
        QMutexLocker lock(&mutex_);
        certificates_.insert(key(url), fingerprint);
    }

    void check(QNetworkReply* reply, const QList<QSslError>& errors,
               QByteArray* pending = nullptr) {
        const auto url = reply->url();
        const auto leaf = reply->sslConfiguration().peerCertificate();
        if (url.scheme() != "https" || leaf.isNull() || errors.isEmpty()) return;
        for (const auto& error : errors) {
            if (error.certificate() != leaf) return;
            switch (error.error()) {
            case QSslError::SelfSignedCertificate:
            case QSslError::HostNameMismatch:
            case QSslError::CertificateUntrusted:
            case QSslError::UnableToGetLocalIssuerCertificate:
            case QSslError::UnableToVerifyFirstCertificate:
                break;
            default:
                return;
            }
        }
        const auto fingerprint = leaf.digest(QCryptographicHash::Sha256);
        if (fingerprint.size() != 32) return;
        QMutexLocker lock(&mutex_);
        const auto expected = certificates_.value(key(url));
        if (expected == fingerprint) reply->ignoreSslErrors(errors);
        else if (pending && expected.isEmpty()) *pending = fingerprint;
    }

private:
    static QString key(const QUrl& url) {
        return url.host().toLower() + ':' + QString::number(url.port(443));
    }

    QMutex mutex_;
    QHash<QString, QByteArray> certificates_;
};

} // namespace videovault::app
