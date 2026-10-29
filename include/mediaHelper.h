#pragma once

#include <QObject>
#include <QNetworkAccessManager>
#include <QQueue>
#include <QTextToSpeech>
#include <QtQml/qqml.h>

class QTimer;

class MediaHelper : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(bool speaking READ isSpeaking NOTIFY speakingChanged)

public:
    explicit MediaHelper(QObject* parent = nullptr);

    // Fetch a CC0 / public-domain thumbnail for a word via Openverse (the
    // same two no-conditions licenses as searchFreeImages — an attribution
    // license would need a credit the app has nowhere to show), with its own
    // "mature=false" filter applied server-side. Lookups are queued and sent
    // a few seconds apart to stay under Openverse's anonymous rate limit.
    // Used to also fall back to Wikipedia's raw page-summary thumbnail when
    // Openverse had nothing — dropped entirely (not just deprioritized):
    // Wikipedia is an uncensored encyclopedia with articles (and thumbnails)
    // on anatomy, art history, sexuality, etc., and its REST summary API has
    // no safe-search parameter at all, so there was no way to keep it as a
    // source and close that hole. This is what got the app rejected from
    // Google Play once already (Sexual Content policy, a nude painting
    // surfaced as a word's auto-fetched image) — do not reintroduce it.
    // Openverse's "mature=false" turned out not to be enough on its own
    // either (it only excludes results their uploaders flagged — the app
    // got rejected a second time for explicit Flickr photos returned for
    // "nipple" / "sexual intercourse"), so ContentFilter now also refuses
    // restricted words outright and skips any result whose title/tags are
    // restricted. Emits nothing (silent, same as any other miss) when a
    // word is refused or every candidate was filtered out.
    // languageId is accepted for call-site compatibility (it selected which
    // Wikipedia language edition to query) but unused now; Openverse search
    // isn't language-scoped. Emits imageFetched(cardIndex, url) when done;
    // silent on failure.
    Q_INVOKABLE void fetchImageUrl(const QString& word, int cardIndex, int languageId = 0);

    // Photo search for the rule-set theory editor's "Search online" photo picker —
    // the same Openverse search and ContentFilter checks as fetchImageUrl,
    // but restricted to the two licenses that need no attribution and
    // allow any use (CC0 and the Public Domain Mark; anything else
    // Openverse returns anyway is skipped), and returning a page of
    // candidates for the creator to choose from rather than taking the
    // first. Emits freeImagesFound(query, results, ok) — results are
    // {thumbnail, url, title, creator, license} maps; ok is false only when
    // the search itself failed (e.g. offline), so the UI can tell "nothing
    // found" from "couldn't search". A restricted query returns no results.
    Q_INVOKABLE void searchFreeImages(const QString& query);
    // Downloads one searchFreeImages() result (its full-size "url", falling
    // back to its "thumbnail"), scaled down to kMaxFreeImageSide, into app
    // storage. Emits freeImageDownloaded(localUrl), or
    // freeImageDownloadFailed().
    Q_INVOKABLE void downloadFreeImage(const QString& url, const QString& thumbnailUrl);

    // Text-to-speech — languageId matches LanguageHelper::Language enum values
    Q_INVOKABLE void speak(const QString& text, int languageId);
    Q_INVOKABLE void stopSpeaking();
    Q_INVOKABLE bool isSpeaking() const;

    // Runtime permissions — request is async; result comes via signal.
    // On desktop permissions are always considered granted.
    Q_INVOKABLE bool hasMicrophonePermission() const;
    Q_INVOKABLE bool hasCameraPermission() const;
    Q_INVOKABLE void requestMicrophonePermission();
    Q_INVOKABLE void requestCameraPermission();

    // Returns a unique, writable output path for a new audio recording.
    Q_INVOKABLE QString newRecordingPath() const;

    // Returns a unique, writable output path for a camera photo.
    Q_INVOKABLE QString newPhotoPath() const;

    // Must be named "create" — that's the only name Qt's QML_SINGLETON
    // machinery recognizes as a custom factory; anything else is silently
    // ignored in favor of default-constructing the singleton instead.
    static QObject* create(QQmlEngine*, QJSEngine*) { return new MediaHelper(); }

signals:
    void imageFetched(int cardIndex, const QString& url);
    void freeImagesFound(const QString& query, const QVariantList& results, bool ok);
    void freeImageDownloaded(const QString& url);
    void freeImageDownloadFailed();
    void speakingChanged();
    void microphonePermissionGranted();
    void cameraPermissionGranted();

private:
    void fetchAndCacheImage(const QString& imgUrl, int cardIndex);
    void downloadAndStoreFreeImage(const QString& url, const QString& fallbackUrl);
    void sendNextImageFetch();

    struct PendingImageFetch {
        QString word;
        int cardIndex;
    };
    QQueue<PendingImageFetch> m_pendingImageFetches;

    QNetworkAccessManager* m_nam;
    QTextToSpeech*         m_tts;
    QTimer*                m_imageFetchTimer;
};
