#include "cloudBackup.h"

#include "appController.h"
#include "firebaseAiHelper.h"
#include "recSetManager.h"
#include "ruleSetManager.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkRequest>
#include <QQmlEngine>
#include <QSaveFile>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>

namespace {
constexpr auto kBackupUrl = "https://europe-west1-passepartout-ca98f.cloudfunctions.net/set_backup";

// Which account this device backs up to — see the class comment.
constexpr auto kLinkedUidKey = "CloudBackup/linkedUid";
// A save happened that no completed sync has uploaded yet. Persisted so a
// sync the app was closed before finishing still happens next launch.
constexpr auto kDirtyKey = "CloudBackup/dirty";
// "<uid>:<sha256 of the last uploaded index>" — lets a save that changed
// nothing (reordering back, re-saving an unchanged set) skip the upload.
constexpr auto kDigestKey = "CloudBackup/lastIndexDigest";
// The "Automatic backup" switch (default on).
constexpr auto kEnabledKey = "CloudBackup/enabled";

// Long enough that typing through a set's words and saving doesn't sync
// after every one; short enough that closing the app soon after still
// usually catches it (and kDirtyKey covers the rest).
constexpr int kDebounceMs = 5000;
constexpr int kSmallRequestTimeoutMs = 30000;
// Inactivity timeout (QNetworkRequest::setTransferTimeout), not a total.
constexpr int kTransferTimeoutMs = 60000;
// After a failed attempt: 30 s, 1 min, 2 min, … up to 15 min.
constexpr int kFirstRetryMs = 30000;
constexpr int kMaxRetryMs = 15 * 60 * 1000;

QString sha256Hex(const QByteArray& data) {
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

QJsonObject parseObject(const QByteArray& body) {
    return QJsonDocument::fromJson(body).object();
}

QString nowIsoUtc() {
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
}
}  // namespace

CloudBackup::CloudBackup(QObject* parent)
    : QObject(parent)
    , m_nam(new QNetworkAccessManager(this))
{
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(kDebounceMs);
    connect(&m_debounce, &QTimer::timeout, this, [this]() { runSync(false); });
    m_retry.setSingleShot(true);
    connect(&m_retry, &QTimer::timeout, this, &CloudBackup::refreshStatus);
}

CloudBackup* CloudBackup::create(QQmlEngine* engine, QJSEngine*) {
    auto* self = new CloudBackup(nullptr);
    self->attach(engine->singletonInstance<AppController*>("AppController", "AppController"),
                 engine->singletonInstance<FirebaseAiHelper*>("FirebaseAiHelper", "FirebaseAiHelper"));
    return self;
}

void CloudBackup::attach(AppController* app, FirebaseAiHelper* auth) {
    m_app = app;
    m_auth = auth;
    if (!m_app || !m_auth) {
        qWarning() << "CloudBackup: AppController or FirebaseAiHelper singleton unavailable";
        return;
    }
    connect(m_app, &AppController::dataSaved, this, &CloudBackup::onDataSaved);
    connect(m_auth, &FirebaseAiHelper::signedInChanged, this, &CloudBackup::onSignedInChanged);
}

QString CloudBackup::mediaDir() {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/backup_media");
}

bool CloudBackup::linked() const {
    if (!m_auth)
        return false;
    const QString uid = m_auth->uid();
    return !uid.isEmpty() && QSettings().value(QLatin1String(kLinkedUidKey)).toString() == uid;
}

void CloudBackup::link() {
    if (!m_auth)
        return;
    QSettings().setValue(QLatin1String(kLinkedUidKey), m_auth->uid());
    emit stateChanged();
}

void CloudBackup::unlink() {
    QSettings s;
    s.remove(QLatin1String(kLinkedUidKey));
    s.remove(QLatin1String(kDigestKey));
    emit stateChanged();
}

bool CloudBackup::enabled() const {
    return QSettings().value(QLatin1String(kEnabledKey), true).toBool();
}

void CloudBackup::setEnabled(bool on) {
    if (on == enabled())
        return;
    QSettings().setValue(QLatin1String(kEnabledKey), on);
    m_retry.stop();
    m_failures = 0;
    if (!on) {
        m_debounce.stop();
        m_error.clear();
    }
    emit stateChanged();
    if (on)
        refreshStatus();
}

void CloudBackup::startJob(Job job) {
    m_job = job;
    m_error.clear();
    emit stateChanged();
}

void CloudBackup::finishJob(const QString& error, bool retryable) {
    m_job = Job::None;
    m_error = error;
    m_pending.clear();
    if (m_hashCacheDirty)
        saveHashCache();
    if (error.isEmpty()) {
        m_failures = 0;
        m_retry.stop();
    } else if (retryable && enabled()) {
        m_retry.start(int(qMin<qint64>(qint64(kFirstRetryMs) << qMin(m_failures, 10), kMaxRetryMs)));
        ++m_failures;
    }
    emit stateChanged();
    if (m_syncAgain && error.isEmpty() && linked()) {
        m_syncAgain = false;
        m_debounce.start();
    }
    m_syncAgain = false;
}

void CloudBackup::applyUsage(const QJsonObject& payload) {
    if (payload.contains(QLatin1String("usedBytes")))
        m_usedBytes = payload.value(QLatin1String("usedBytes")).toInteger();
    if (payload.contains(QLatin1String("limitBytes")))
        m_limitBytes = payload.value(QLatin1String("limitBytes")).toInteger();
    m_statusKnown = true;
    emit statusChanged();
}

void CloudBackup::onDataSaved() {
    QSettings().setValue(QLatin1String(kDirtyKey), true);
    if (m_job == Job::Sync) {
        m_savedDuringSync = true;
        m_syncAgain = true;
        return;
    }
    if (linked() && enabled())
        m_debounce.start();
}

void CloudBackup::onSignedInChanged() {
    m_debounce.stop();
    m_statusKnown = false;
    m_backupExists = false;
    m_usedBytes = 0;
    m_lastBackupAt.clear();
    m_wordSetCount = m_ruleSetCount = 0;
    m_neededBytes = 0;
    m_retry.stop();
    m_failures = 0;
    m_error.clear();
    emit statusChanged();
    emit stateChanged();
    if (m_auth && m_auth->isSignedIn())
        refreshStatus();
}

// ── Networking ──────────────────────────────────────────────────────────────

void CloudBackup::call(const QString& action, const QUrlQuery& query, const QByteArray& body,
                       const QByteArray& contentType, int timeoutMs, Done done) {
    m_auth->ensureSignedIn([this, action, query, body, contentType, timeoutMs, done = std::move(done)]
                           (bool ok, const QString& idTokenOrError) mutable {
        if (!ok) {
            done(401, R"({"code":"unauthorized"})", nullptr);
            return;
        }
        QUrl url{QLatin1String(kBackupUrl)};
        QUrlQuery q = query;
        q.addQueryItem(QStringLiteral("action"), action);
        url.setQuery(q);

        QNetworkRequest req(url);
        req.setHeader(QNetworkRequest::ContentTypeHeader, contentType);
        req.setRawHeader("Authorization", "Bearer " + idTokenOrError.toUtf8());
        req.setTransferTimeout(timeoutMs);

        auto* reply = m_nam->post(req, body);
        connect(reply, &QNetworkReply::finished, this, [reply, done = std::move(done)]() {
            reply->deleteLater();
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            done(status, reply->readAll(), reply);
        });
    });
}

QString CloudBackup::messageFor(int status, const QByteArray& body, QNetworkReply* reply) const {
    const QJsonObject payload = parseObject(body);
    const QString code = payload.value(QLatin1String("code")).toString();
    if (code == QLatin1String("backup_full")) {
        const qint64 limitMb = payload.value(QLatin1String("limitBytes")).toInteger(m_limitBytes) / (1024 * 1024);
        const qint64 projected = payload.value(QLatin1String("projectedBytes")).toInteger();
        if (projected > 0)
            return tr("Your sets don't fit in the cloud backup: they need %1 MB, and the limit is %2 MB. "
                      "Delete some photos, recordings or sets to keep backing up.")
                .arg(QString::number(double(projected) / (1024 * 1024), 'f', 1)).arg(limitMb);
        return tr("Your cloud backup is full (limit %1 MB). "
                  "Delete some photos, recordings or sets to keep backing up.").arg(limitMb);
    }
    if (code == QLatin1String("file_too_large"))
        return tr("A photo or recording is too large to back up (max 25 MB).");
    if (code == QLatin1String("no_backup") || (status == 404 && code.isEmpty()))
        return tr("There's no backup for this account yet.");
    if (code == QLatin1String("unauthorized") || status == 401)
        return tr("Your session expired — please sign in again.");
    if (status == 0 && reply && reply->error() != QNetworkReply::NoError
            && reply->error() != QNetworkReply::OperationCanceledError)
        return tr("Couldn't reach the server. Check your internet connection and try again.");
    return tr("Something went wrong. Please try again.");
}

bool CloudBackup::isRetryable(int status, const QByteArray& body) {
    // Too big for the backup: retrying the same data can't help, and the
    // edit that makes it fit triggers a sync by itself.
    const QString code = parseObject(body).value(QLatin1String("code")).toString();
    return status != 413 && code != QLatin1String("backup_full") && code != QLatin1String("file_too_large");
}

void CloudBackup::setNeededBytes(qint64 bytes) {
    if (m_neededBytes == bytes)
        return;
    m_neededBytes = bytes;
    emit statusChanged();
}

void CloudBackup::failSync(int status, const QByteArray& body, QNetworkReply* reply) {
    const QString code = parseObject(body).value(QLatin1String("code")).toString();
    if (code != QLatin1String("backup_full")) {
        finishJob(messageFor(status, body, reply), isRetryable(status, body));
        return;
    }
    // The snapshot's own total rather than the server's projectedBytes,
    // which only `begin` refusals carry; the two agree.
    qint64 needed = m_indexBytes.size();
    for (const auto& m : std::as_const(m_snapshot.media))
        needed += m.size;
    const bool wasFull = m_neededBytes > 0;
    setNeededBytes(needed);
    finishJob(tr("Your sets don't fit in the cloud backup: they need %1 MB, and the limit is %2 MB. "
                 "Delete some photos, recordings or sets to keep backing up.")
                  .arg(QString::number(double(needed) / (1024 * 1024), 'f', 1))
                  .arg(m_limitBytes / (1024 * 1024)),
              false);
    if (!wasFull)
        emit backupFull();
}

// ── Status ──────────────────────────────────────────────────────────────────

void CloudBackup::retry() {
    m_retry.stop();
    refreshStatus();
}

void CloudBackup::refreshStatus() {
    if (!m_auth || !m_auth->isSignedIn() || busy())
        return;
    startJob(Job::Status);
    call(QStringLiteral("status"), {}, "{}", "application/json", kSmallRequestTimeoutMs,
         [this](int status, const QByteArray& body, QNetworkReply* reply) {
        if (status != 200) {
            finishJob(messageFor(status, body, reply));
            return;
        }
        const QJsonObject payload = parseObject(body);
        m_backupExists = payload.value(QLatin1String("exists")).toBool();
        m_lastBackupAt = payload.value(QLatin1String("updatedAt")).toString();
        m_wordSetCount = payload.value(QLatin1String("wordSetCount")).toInt();
        m_ruleSetCount = payload.value(QLatin1String("ruleSetCount")).toInt();
        applyUsage(payload);
        finishJob();

        // With the switch off, only the status shown in CloudBackupPopup.
        if (!enabled())
            return;
        if (linked()) {
            runSync(false);
        } else if (!m_backupExists) {
            link();
            runSync(true);
        } else {
            restore();
        }
    });
}

// ── Sync ────────────────────────────────────────────────────────────────────

void CloudBackup::runSync(bool force) {
    if (!m_app || !m_auth || !m_auth->isSignedIn() || !linked() || !enabled())
        return;
    if (busy()) {
        m_syncAgain = true;
        return;
    }
    m_debounce.stop();
    startJob(Job::Sync);
    m_savedDuringSync = false;

    m_snapshot = buildSnapshot();
    m_indexBytes = QJsonDocument(m_snapshot.index).toJson(QJsonDocument::Compact);
    m_indexDigest = m_auth->uid() + QLatin1Char(':') + sha256Hex(m_indexBytes);

    QSettings s;
    if (!force && m_backupExists && s.value(QLatin1String(kDigestKey)).toString() == m_indexDigest) {
        s.setValue(QLatin1String(kDirtyKey), false);
        finishJob();
        return;
    }

    QJsonObject keep;
    for (auto it = m_snapshot.media.cbegin(); it != m_snapshot.media.cend(); ++it)
        keep[it.key()] = it->size;
    const QJsonObject body{{QStringLiteral("keep"), keep},
                           {QStringLiteral("indexBytes"), qint64(m_indexBytes.size())}};

    call(QStringLiteral("begin"), {}, QJsonDocument(body).toJson(QJsonDocument::Compact),
         "application/json", kSmallRequestTimeoutMs,
         [this](int status, const QByteArray& body, QNetworkReply* reply) {
        const QJsonObject payload = parseObject(body);
        applyUsage(payload);
        if (status != 200) {
            failSync(status, body, reply);
            return;
        }
        m_pending.clear();
        for (const auto& v : payload.value(QLatin1String("missing")).toArray()) {
            if (m_snapshot.media.contains(v.toString()))
                m_pending << v.toString();
        }
        m_progressDone = 0;
        m_progressTotal = int(m_pending.size());
        emit progressChanged();
        uploadNextMedia();
    });
}

void CloudBackup::uploadNextMedia() {
    if (m_pending.isEmpty()) {
        uploadIndex();
        return;
    }
    const QString hash = m_pending.takeFirst();
    const BackupIndex::MediaFile file = m_snapshot.media.value(hash);
    QFile f(file.localPath);
    const QByteArray data = f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    if (sha256Hex(data) != hash) {
        // Changed or deleted since the snapshot was taken — the edit that
        // did it saved, so a fresh sync is due anyway.
        m_hashCache.remove(file.localPath);
        m_syncAgain = true;
        finishJob();
        return;
    }
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("hash"), hash);
    call(QStringLiteral("put_media"), query, data, "application/octet-stream", kTransferTimeoutMs,
         [this](int status, const QByteArray& body, QNetworkReply* reply) {
        applyUsage(parseObject(body));
        if (status != 200) {
            failSync(status, body, reply);
            return;
        }
        ++m_progressDone;
        emit progressChanged();
        uploadNextMedia();
    });
}

void CloudBackup::uploadIndex() {
    call(QStringLiteral("put_index"), {}, m_indexBytes, "application/json", kTransferTimeoutMs,
         [this](int status, const QByteArray& body, QNetworkReply* reply) {
        applyUsage(parseObject(body));
        if (status != 200) {
            failSync(status, body, reply);
            return;
        }
        QSettings s;
        s.setValue(QLatin1String(kDigestKey), m_indexDigest);
        if (!m_savedDuringSync)
            s.setValue(QLatin1String(kDirtyKey), false);
        m_backupExists = true;
        m_neededBytes = 0;
        m_lastBackupAt = nowIsoUtc();
        m_wordSetCount = int(m_snapshot.index.value(QLatin1String("words")).toObject()
                                 .value(QLatin1String("sets")).toArray().size());
        m_ruleSetCount = int(m_snapshot.index.value(QLatin1String("rules")).toObject()
                                 .value(QLatin1String("sets")).toArray().size());
        emit statusChanged();
        finishJob();
    });
}

// ── Snapshot + hash cache ───────────────────────────────────────────────────

BackupIndex::Snapshot CloudBackup::buildSnapshot() {
    auto readRoot = [](const QString& path) {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? parseObject(f.readAll()) : QJsonObject();
    };
    loadHashCache();
    QSet<QString> used;
    auto snapshot = BackupIndex::build(readRoot(m_app->dataFilePath()), readRoot(m_app->ruleDataFilePath()),
                                       [&](const QString& path, qint64* size) {
        used.insert(path);
        return cachedHash(path, size);
    });
    // Forget files no set uses any more, so the cache doesn't grow forever.
    for (auto it = m_hashCache.begin(); it != m_hashCache.end();) {
        if (!used.contains(it.key())) {
            it = m_hashCache.erase(it);
            m_hashCacheDirty = true;
        } else {
            ++it;
        }
    }
    return snapshot;
}

QString CloudBackup::cachedHash(const QString& localPath, qint64* size) {
    const QFileInfo fi(localPath);
    if (!fi.isFile())
        return {};
    const qint64 mtime = fi.lastModified().toMSecsSinceEpoch();
    const auto it = m_hashCache.constFind(localPath);
    if (it != m_hashCache.constEnd() && it->size == fi.size() && it->mtime == mtime) {
        *size = it->size;
        return it->hash;
    }
    const QString hash = BackupIndex::sha256OfFile(localPath, size);
    if (!hash.isEmpty()) {
        m_hashCache.insert(localPath, HashEntry{*size, mtime, hash});
        m_hashCacheDirty = true;
    }
    return hash;
}

static QString hashCachePath() {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/backup_hashes.json");
}

void CloudBackup::loadHashCache() {
    if (m_hashCacheLoaded)
        return;
    m_hashCacheLoaded = true;
    QFile f(hashCachePath());
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QJsonObject root = parseObject(f.readAll());
    for (auto it = root.begin(); it != root.end(); ++it) {
        const QJsonArray e = it.value().toArray();
        if (e.size() == 3 && BackupIndex::isValidHash(e.at(2).toString()))
            m_hashCache.insert(it.key(), HashEntry{e.at(0).toInteger(), e.at(1).toInteger(), e.at(2).toString()});
    }
}

void CloudBackup::saveHashCache() {
    QJsonObject root;
    for (auto it = m_hashCache.cbegin(); it != m_hashCache.cend(); ++it)
        root[it.key()] = QJsonArray{it->size, it->mtime, it->hash};
    QSaveFile f(hashCachePath());
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
        if (f.commit())
            m_hashCacheDirty = false;
    }
}

// ── Restore ─────────────────────────────────────────────────────────────────

void CloudBackup::restore() {
    if (!m_app || !m_auth || !m_auth->isSignedIn() || busy())
        return;
    m_debounce.stop();
    startJob(Job::Restore);
    m_progressDone = m_progressTotal = 0;
    emit progressChanged();

    call(QStringLiteral("get_index"), {}, {}, "application/json", kTransferTimeoutMs,
         [this](int status, const QByteArray& body, QNetworkReply* reply) {
        if (status == 404) {
            // Deleted since the status check (from another device): nothing
            // to merge, so start backing up this device's sets.
            m_backupExists = false;
            emit statusChanged();
            finishJob();
            link();
            runSync(true);
            return;
        }
        if (status != 200) {
            finishJob(messageFor(status, body, reply));
            return;
        }
        m_restoreIndex = parseObject(body);
        const int format = m_restoreIndex.value(QLatin1String("format")).toInt();
        if (format < 1 || format > BackupIndex::kFormat
                || !m_restoreIndex.value(QLatin1String("words")).isObject()
                || !m_restoreIndex.value(QLatin1String("rules")).isObject()) {
            // Not retried: the same index would come back. Nothing is linked
            // either, so this device never overwrites a backup it can't read.
            finishJob(format > BackupIndex::kFormat
                          ? tr("This backup was made by a newer version of Passepartout. Update the app to restore it.")
                          : tr("Something went wrong. Please try again."),
                      false);
            return;
        }
        m_restoreMedia = BackupIndex::mediaTable(m_restoreIndex);
        QDir().mkpath(mediaDir());
        m_pending.clear();
        for (auto it = m_restoreMedia.cbegin(); it != m_restoreMedia.cend(); ++it) {
            // Already here from an earlier (perhaps interrupted) attempt.
            const QString local = mediaDir() + QLatin1Char('/') + BackupIndex::mediaFileName(it.key(), it->ext);
            if (BackupIndex::sha256OfFile(local) != it.key())
                m_pending << it.key();
        }
        m_progressTotal = int(m_restoreMedia.size());
        m_progressDone = m_progressTotal - int(m_pending.size());
        emit progressChanged();
        downloadNextMedia();
    });
}

void CloudBackup::downloadNextMedia() {
    if (m_pending.isEmpty()) {
        applyRestore();
        return;
    }
    const QString hash = m_pending.takeFirst();
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("hash"), hash);
    call(QStringLiteral("get_media"), query, {}, "application/json", kTransferTimeoutMs,
         [this, hash](int status, const QByteArray& body, QNetworkReply* reply) {
        if (status == 404) {
            // Lost on the server — merge the rest; the words that used it
            // just come back without that picture/recording.
            QJsonObject table = m_restoreIndex.value(QLatin1String("media")).toObject();
            table.remove(hash);
            m_restoreIndex[QLatin1String("media")] = table;
        } else if (status != 200 || sha256Hex(body) != hash) {
            finishJob(messageFor(status == 200 ? 500 : status, body, reply));
            return;
        } else {
            QSaveFile out(mediaDir() + QLatin1Char('/')
                          + BackupIndex::mediaFileName(hash, m_restoreMedia.value(hash).ext));
            if (!out.open(QIODevice::WriteOnly) || out.write(body) != body.size() || !out.commit()) {
                finishJob(tr("Couldn't save the restored files. Check that your device has free space."));
                return;
            }
        }
        ++m_progressDone;
        emit progressChanged();
        downloadNextMedia();
    });
}

void CloudBackup::applyRestore() {
    auto readRoot = [](const QString& path) {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? parseObject(f.readAll()) : QJsonObject();
    };
    // Whatever the user created while this was downloading is in memory;
    // put it on disk so the merge below starts from it.
    m_app->saveData();
    const QJsonObject localWords = readRoot(m_app->dataFilePath());
    const QJsonObject localRules = readRoot(m_app->ruleDataFilePath());
    const QJsonObject localIndex = buildSnapshot().index;
    //: Added to the name of a set restored from the cloud backup when this
    //: device already has a different set with the same name, e.g.
    //: "Kitchen (backup)". Keep the leading space if your language uses one.
    const QString suffix = tr(" (backup)");
    const BackupIndex::Merged merged = BackupIndex::merge(localWords, localRules, localIndex,
                                                          m_restoreIndex, mediaDir(), suffix);

    if (merged.added > 0 && !m_app->replaceAllData(merged.words, merged.rules)) {
        finishJob(tr("Couldn't save the restored files. Check that your device has free space."));
        return;
    }

    // Downloaded files no set uses: those of backup sets that turned out to
    // be here already, and leftovers from earlier merges whose sets were
    // deleted since.
    QSet<QString> used;
    for (const QString& path : m_app->recSetManager()->mediaPaths() + m_app->ruleSetManager()->mediaPaths()) {
        const QUrl url(path);
        used.insert(QFileInfo(url.isLocalFile() ? url.toLocalFile() : path).fileName());
    }
    QDir dir(mediaDir());
    for (const QString& name : dir.entryList(QDir::Files))
        if (!used.contains(name))
            dir.remove(name);

    m_restoreIndex = {};
    m_restoreMedia.clear();
    link();
    QSettings().remove(QLatin1String(kDigestKey));
    finishJob();
    emit restoreFinished(merged.added);
    // Upload the merged sets (or, if nothing was added, whatever this device
    // has that the backup doesn't).
    runSync(true);
}

// ── Delete ──────────────────────────────────────────────────────────────────

void CloudBackup::deleteBackup() {
    if (!m_auth || !m_auth->isSignedIn() || busy())
        return;
    m_debounce.stop();
    startJob(Job::Delete);
    call(QStringLiteral("delete"), {}, "{}", "application/json", kSmallRequestTimeoutMs,
         [this](int status, const QByteArray& body, QNetworkReply* reply) {
        if (status != 200) {
            finishJob(messageFor(status, body, reply));
            return;
        }
        unlink();
        QSettings().setValue(QLatin1String(kEnabledKey), false);
        m_backupExists = false;
        m_neededBytes = 0;
        m_usedBytes = 0;
        m_lastBackupAt.clear();
        m_wordSetCount = m_ruleSetCount = 0;
        emit statusChanged();
        finishJob();
    });
}
