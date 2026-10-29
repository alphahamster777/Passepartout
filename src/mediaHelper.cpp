#include "mediaHelper.h"

#include "contentFilter.h"

#include <QNetworkReply>
#include <QNetworkRequest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QUrl>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QBuffer>
#include <QImage>
#include <QImageReader>
#include <QDateTime>
#include <QStandardPaths>
#include <QCoreApplication>
#include <QPermission>
#include <QVariantList>
#include <QTimer>
#include <algorithm>

// Maps LanguageHelper::Language enum ordinals to QLocale
static QLocale localeFor(int langId) {
    switch (langId) {
    case  0: return QLocale(QLocale::English);
    case  1: return QLocale(QLocale::Chinese);
    case  2: return QLocale(QLocale::Hindi);
    case  3: return QLocale(QLocale::Spanish);
    case  4: return QLocale(QLocale::French);
    case  5: return QLocale(QLocale::Arabic);
    case  6: return QLocale(QLocale::Bengali);
    case  7: return QLocale(QLocale::Russian);
    case  8: return QLocale(QLocale::Portuguese);
    case  9: return QLocale(QLocale::Urdu);
    case 10: return QLocale(QLocale::German);
    case 11: return QLocale(QLocale::Japanese);
    case 12: return QLocale(QLocale::Italian);
    case 13: return QLocale(QLocale::Dutch);
    case 14: return QLocale(QLocale::Polish);
    case 15: return QLocale(QLocale::Vietnamese);
    case 16: return QLocale(QLocale::Ukrainian);
    case 17: return QLocale(QLocale::Persian);
    case 18: return QLocale(QLocale::Swedish);
    case 19: return QLocale(QLocale::Finnish);
    case 20: return QLocale(QLocale::Czech);
    case 21: return QLocale(QLocale::Hungarian);
    case 22: return QLocale(QLocale::Korean);
    case 23: return QLocale(QLocale::Romanian);
    case 24: return QLocale(QLocale::NorwegianBokmal);
    case 25: return QLocale(QLocale::Turkish);
    case 26: return QLocale(QLocale::Indonesian);
    case 27: return QLocale(QLocale::Hebrew);
    case 28: return QLocale(QLocale::Serbian);
    case 29: return QLocale(QLocale::Danish);
    case 30: return QLocale(QLocale::Bulgarian);
    case 31: return QLocale(QLocale::Catalan);
    case 32: return QLocale(QLocale::Slovak);
    case 33: return QLocale(QLocale::Thai);
    case 34: return QLocale(QLocale::Greek);
    case 35: return QLocale(QLocale::Lithuanian);
    case 36: return QLocale(QLocale::Croatian);
    case 37: return QLocale(QLocale::Estonian);
    case 38: return QLocale(QLocale::Latvian);
    case 39: return QLocale(QLocale::Albanian);
    case 40: return QLocale(QLocale::Georgian);
    case 41: return QLocale(QLocale::Armenian);
    case 42: return QLocale(QLocale::Azerbaijani);
    case 43: return QLocale(QLocale::Kazakh);
    case 44: return QLocale(QLocale::Belarusian);
    case 45: return QLocale(QLocale::Basque);
    case 46: return QLocale(QLocale::Galician);
    case 47: return QLocale(QLocale::Welsh);
    case 48: return QLocale(QLocale::Tamil);
    case 49: return QLocale(QLocale::Malay);
    case 50: return QLocale(QLocale::Marathi);
    case 51: return QLocale(QLocale::Swahili);
    case 52: return QLocale(QLocale::Slovenian);
    case 53: return QLocale(QLocale::Icelandic);
    case 54: return QLocale(QLocale::Filipino);
    case 55: return QLocale(QLocale::Afrikaans);
    default: return QLocale(QLocale::English);
    }
}

MediaHelper::MediaHelper(QObject* parent)
    : QObject(parent)
    , m_nam(new QNetworkAccessManager(this))
    , m_tts(new QTextToSpeech(this))
    , m_imageFetchTimer(new QTimer(this))
{
    m_imageFetchTimer->setSingleShot(true);
    connect(m_imageFetchTimer, &QTimer::timeout, this, &MediaHelper::sendNextImageFetch);
    connect(m_tts, &QTextToSpeech::stateChanged, this, [this](QTextToSpeech::State) {
        emit speakingChanged();
    });
}

// True if an Openverse result's own metadata (title + tags) contains a
// restricted term — a second line of defense for when the search word itself
// is innocent but the photo that matched it isn't.
static bool openverseResultIsRestricted(const QJsonObject& result) {
    QString metadata = result[QStringLiteral("title")].toString();
    for (const auto& tag : result[QStringLiteral("tags")].toArray()) {
        metadata += QLatin1Char(' ');
        metadata += tag.toObject()[QStringLiteral("name")].toString();
    }
    return result[QStringLiteral("mature")].toBool()
        || ContentFilter::containsRestrictedTerm(metadata, ContentFilter::Scope::ImageQuery);
}

// Openverse's anonymous limit is 20 requests a minute (and 200 a day) per
// IP; over it the API answers 429. Turning on auto-fetch for a set fetches
// every card at once, so lookups are queued and sent at least this far
// apart instead.
constexpr int kImageFetchSpacingMs = 3100;

// Openverse can hang for a minute before answering an uncached search with
// a 504 when its backend is down (as it was in October 2026); give up
// sooner so the free-photo picker can say so.
constexpr int kOpenverseTimeoutMs = 25000;

// CC0 waives every right and the Public Domain Mark labels works with none
// left, so neither asks for attribution or limits use. Asked for with
// "license=cc0,pdm", and re-checked per result rather than trusted.
static QString unrestrictedLicenseLabel(const QJsonObject& result) {
    const QString license = result[QStringLiteral("license")].toString().toLower();
    if (license == QLatin1String("cc0")) return QStringLiteral("CC0");
    if (license == QLatin1String("pdm")) return QStringLiteral("Public Domain");
    return {};
}

static QNetworkRequest openverseSearchRequest(const QString& query, int pageSize) {
    QUrl url(QStringLiteral("https://api.openverse.org/v1/images/?q=")
             + QString::fromUtf8(QUrl::toPercentEncoding(query))
             + QStringLiteral("&license=cc0,pdm&mature=false&page_size=%1").arg(pageSize));
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Passepartout/1.0"));
    req.setTransferTimeout(kOpenverseTimeoutMs);
    return req;
}

void MediaHelper::fetchImageUrl(const QString& word, int cardIndex, int languageId) {
    Q_UNUSED(languageId); // kept for call-site compatibility — see header comment
    // A restricted word never reaches the image search at all — see the
    // header comment for why Openverse's own filter isn't enough by itself.
    if (ContentFilter::containsRestrictedTerm(word, ContentFilter::Scope::ImageQuery))
        return;
    // A card asked for again (e.g. Fetch tapped twice) keeps its place.
    for (const auto& pending : std::as_const(m_pendingImageFetches))
        if (pending.cardIndex == cardIndex && pending.word == word)
            return;
    m_pendingImageFetches.enqueue({word, cardIndex});
    if (!m_imageFetchTimer->isActive())
        sendNextImageFetch();
}

void MediaHelper::sendNextImageFetch() {
    if (m_pendingImageFetches.isEmpty())
        return;
    const PendingImageFetch next = m_pendingImageFetches.dequeue();
    m_imageFetchTimer->start(kImageFetchSpacingMs);

    // No API key required. "mature=false" applies Openverse's own
    // safe-search filter. Asks for a page of candidates rather than just one
    // so a result whose own title/tags are restricted can be skipped in
    // favor of the next.
    auto* reply = m_nam->get(openverseSearchRequest(next.word, 20));
    const int cardIndex = next.cardIndex;
    connect(reply, &QNetworkReply::finished, this, [this, reply, cardIndex]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError)
            return;
        const auto results = QJsonDocument::fromJson(reply->readAll())
                                 .object()[QStringLiteral("results")].toArray();
        for (const auto& value : results) {
            const auto result = value.toObject();
            if (unrestrictedLicenseLabel(result).isEmpty() || openverseResultIsRestricted(result))
                continue;
            QString imgUrl = result[QStringLiteral("thumbnail")].toString();
            if (imgUrl.isEmpty())
                imgUrl = result[QStringLiteral("url")].toString();
            if (!imgUrl.isEmpty()) {
                fetchAndCacheImage(imgUrl, cardIndex);
                return;
            }
        }
    });
}

namespace {
// Big enough for a full-width photo on any phone screen, small enough to
// keep rule sets (and their .ppset exports) light — Openverse originals can
// be tens of megapixels.
constexpr int kMaxFreeImageSide = 1600;
constexpr int kFreeImagePageSize = 20;
}

void MediaHelper::searchFreeImages(const QString& query) {
    const QString trimmed = query.trimmed();
    if (trimmed.isEmpty() || ContentFilter::containsRestrictedTerm(trimmed, ContentFilter::Scope::ImageQuery)) {
        emit freeImagesFound(query, {}, true);
        return;
    }

    auto* reply = m_nam->get(openverseSearchRequest(trimmed, kFreeImagePageSize));
    connect(reply, &QNetworkReply::finished, this, [this, reply, query]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            emit freeImagesFound(query, {}, false);
            return;
        }
        QVariantList found;
        const auto results = QJsonDocument::fromJson(reply->readAll())
                                 .object()[QStringLiteral("results")].toArray();
        for (const auto& value : results) {
            const auto result = value.toObject();
            const QString license = unrestrictedLicenseLabel(result);
            if (license.isEmpty() || openverseResultIsRestricted(result))
                continue;
            const QString full = result[QStringLiteral("url")].toString();
            const QString thumbnail = result[QStringLiteral("thumbnail")].toString();
            if (full.isEmpty() && thumbnail.isEmpty())
                continue;
            found.append(QVariantMap{
                {QStringLiteral("url"), full.isEmpty() ? thumbnail : full},
                {QStringLiteral("thumbnail"), thumbnail.isEmpty() ? full : thumbnail},
                {QStringLiteral("title"), result[QStringLiteral("title")].toString()},
                {QStringLiteral("creator"), result[QStringLiteral("creator")].toString()},
                {QStringLiteral("license"), license}
            });
        }
        emit freeImagesFound(query, found, true);
    });
}

void MediaHelper::downloadFreeImage(const QString& url, const QString& thumbnailUrl) {
    downloadAndStoreFreeImage(url, thumbnailUrl == url ? QString() : thumbnailUrl);
}

void MediaHelper::downloadAndStoreFreeImage(const QString& url, const QString& fallbackUrl) {
    QNetworkRequest req{QUrl(url)};
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Passepartout/1.0"));
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(kOpenverseTimeoutMs);
    auto* reply = m_nam->get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply, fallbackUrl]() {
        reply->deleteLater();
        QImage img;
        if (reply->error() == QNetworkReply::NoError) {
            QByteArray data = reply->readAll();
            QBuffer buf(&data);
            buf.open(QIODevice::ReadOnly);
            QImageReader reader(&buf);
            reader.setAutoTransform(true);
            // Decoded straight to the target size — a full-resolution
            // original can be too big to decode comfortably on a phone.
            const QSize size = reader.size();
            if (size.isValid() && std::max(size.width(), size.height()) > kMaxFreeImageSide)
                reader.setScaledSize(size.scaled(kMaxFreeImageSide, kMaxFreeImageSide, Qt::KeepAspectRatio));
            img = reader.read();
        }
        if (img.isNull()) {
            // Original hosts (Flickr, museums, …) are less reliable than
            // Openverse's own thumbnail service.
            if (!fallbackUrl.isEmpty())
                downloadAndStoreFreeImage(fallbackUrl, QString());
            else
                emit freeImageDownloadFailed();
            return;
        }

        const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
                            + QStringLiteral("/free_images/");
        QDir().mkpath(dir);
        const QString ts = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmsszzz"));
        // PNG only where transparency needs keeping (clip art, diagrams) —
        // as PNG a photo would be several times the size of a JPEG.
        const bool alpha = img.hasAlphaChannel();
        const QString path = dir + ts + (alpha ? QStringLiteral(".png") : QStringLiteral(".jpg"));
        if (img.save(path, alpha ? "PNG" : "JPG", alpha ? -1 : 88))
            emit freeImageDownloaded(QUrl::fromLocalFile(path).toString());
        else
            emit freeImageDownloadFailed();
    });
}

void MediaHelper::speak(const QString& text, int languageId) {
    if (m_tts->state() == QTextToSpeech::Speaking)
        m_tts->stop();
    m_tts->setLocale(localeFor(languageId));
    m_tts->say(text);
}

void MediaHelper::stopSpeaking() {
    m_tts->stop();
}

bool MediaHelper::isSpeaking() const {
    return m_tts->state() == QTextToSpeech::Speaking;
}

// ── Permissions ───────────────────────────────────────────────────────────────

bool MediaHelper::hasMicrophonePermission() const {
    return qApp->checkPermission(QMicrophonePermission{}) == Qt::PermissionStatus::Granted;
}

bool MediaHelper::hasCameraPermission() const {
    return qApp->checkPermission(QCameraPermission{}) == Qt::PermissionStatus::Granted;
}

void MediaHelper::requestMicrophonePermission() {
    qApp->requestPermission(QMicrophonePermission{}, this, [this](const QPermission& perm) {
        if (perm.status() == Qt::PermissionStatus::Granted)
            emit microphonePermissionGranted();
    });
}

void MediaHelper::requestCameraPermission() {
    qApp->requestPermission(QCameraPermission{}, this, [this](const QPermission& perm) {
        if (perm.status() == Qt::PermissionStatus::Granted)
            emit cameraPermissionGranted();
    });
}

// ── Path helpers ──────────────────────────────────────────────────────────────

QString MediaHelper::newRecordingPath() const {
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
                  + QStringLiteral("/recordings/");
    QDir().mkpath(dir);
    QString ts = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"));
    return dir + QStringLiteral("rec_") + ts + QStringLiteral(".m4a");
}

QString MediaHelper::newPhotoPath() const {
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
                  + QStringLiteral("/photos/");
    QDir().mkpath(dir);
    QString ts = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"));
    return dir + QStringLiteral("photo_") + ts + QStringLiteral(".jpg");
}

// ── Private helpers ───────────────────────────────────────────────────────────

void MediaHelper::fetchAndCacheImage(const QString& imgUrl, int cardIndex) {
    QNetworkRequest req(imgUrl);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Passepartout/1.0"));
    req.setTransferTimeout(kOpenverseTimeoutMs);
    auto* reply = m_nam->get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply, cardIndex]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError)
            return;

        // The source CDN may serve WebP regardless of the URL extension.
        // Decode with QImageReader (auto-detects format) and re-save as PNG
        // so we always emit a format Qt can display on every platform.
        QByteArray data = reply->readAll();
        QBuffer buf(&data);
        buf.open(QIODevice::ReadOnly);
        QImageReader reader(&buf);
        QImage img = reader.read();
        if (img.isNull())
            return;

        QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
                      + QStringLiteral("/wiki_images/");
        QDir().mkpath(dir);
        // Include timestamp so images from different word sets (or different fetch
        // sessions) never collide even when both sets have a word at the same index.
        QString ts = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmsszzz"));
        QString path = dir + ts + QLatin1Char('_') + QString::number(cardIndex) + QStringLiteral(".png");
        if (img.save(path, "PNG"))
            emit imageFetched(cardIndex, QUrl::fromLocalFile(path).toString());
    });
}
