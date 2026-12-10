#pragma once

#include <QHash>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QUrlQuery>
#include <QtQml/qqml.h>

#include <functional>

#include "backupIndex.h"

class AppController;
class FirebaseAiHelper;
class QQmlEngine;
class QJSEngine;

// Backs the user's sets (word sets, rule sets, libraries, and every local
// photo/recording they use) up to the set_backup Cloud Function
// (functions/backup.py), so reinstalling the app — or moving to a new
// phone — and signing in with the same Google account gets them all back.
// The server caps each account at 100 MB; usedBytes/limitBytes report where
// this one stands.
//
// Automatic once "linked": a few seconds after every AppController::
// saveData(), a sync uploads a fresh index plus whichever media files the
// server doesn't have yet (see BackupIndex for the format).
//
// A device that isn't linked to the signed-in account yet (a fresh install,
// a new phone, another account) first merges that account's backup into
// its own sets (BackupIndex::merge — nothing local is overwritten; name
// clashes get a " (backup)" suffix), then links and uploads the merged
// result. Nothing is uploaded before that merge succeeds, so an empty new
// install can never overwrite the backup it's supposed to restore from;
// while offline it keeps retrying (with backoff), and the user can create
// sets meanwhile. The link is remembered in QSettings, which Android's own
// backup deliberately doesn't carry to a new device (see
// data_extraction_rules.xml).
//
// `enabled` (default on) is the user's "Automatic backup" switch; deleting
// the cloud backup turns it off.
class CloudBackup : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)
    Q_PROPERTY(bool restoring READ restoring NOTIFY stateChanged)
    Q_PROPERTY(bool linked READ linked NOTIFY stateChanged)
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY stateChanged)
    // Translated message for the last failed sync/restore/delete, "" if the
    // last one succeeded.
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY stateChanged)

    // From the last status/sync response. statusKnown is false until the
    // first one of this session arrives.
    Q_PROPERTY(bool statusKnown READ statusKnown NOTIFY statusChanged)
    Q_PROPERTY(bool backupExists READ backupExists NOTIFY statusChanged)
    Q_PROPERTY(double usedBytes READ usedBytes NOTIFY statusChanged)
    Q_PROPERTY(double limitBytes READ limitBytes NOTIFY statusChanged)
    // What this device's sets need, when the last sync was refused for not
    // fitting under limitBytes; 0 otherwise.
    Q_PROPERTY(double neededBytes READ neededBytes NOTIFY statusChanged)
    // ISO 8601 UTC, "" if unknown.
    Q_PROPERTY(QString lastBackupAt READ lastBackupAt NOTIFY statusChanged)
    Q_PROPERTY(int backupWordSetCount READ backupWordSetCount NOTIFY statusChanged)
    Q_PROPERTY(int backupRuleSetCount READ backupRuleSetCount NOTIFY statusChanged)

    // Merge progress: media files fetched so far / to fetch.
    Q_PROPERTY(int progressDone READ progressDone NOTIFY progressChanged)
    Q_PROPERTY(int progressTotal READ progressTotal NOTIFY progressChanged)

public:
    // No default argument: QML_SINGLETON prefers default construction over
    // create() when it's available, and create() is what wires this to the
    // AppController/FirebaseAiHelper singletons (see AppController's
    // constructor comment).
    explicit CloudBackup(QObject* parent);

    bool busy() const { return m_job != Job::None; }
    bool restoring() const { return m_job == Job::Restore; }
    bool linked() const;
    bool enabled() const;
    void setEnabled(bool on);
    QString errorMessage() const { return m_error; }

    bool statusKnown() const { return m_statusKnown; }
    bool backupExists() const { return m_backupExists; }
    double usedBytes() const { return double(m_usedBytes); }
    double limitBytes() const { return double(m_limitBytes); }
    double neededBytes() const { return double(m_neededBytes); }
    QString lastBackupAt() const { return m_lastBackupAt; }
    int backupWordSetCount() const { return m_wordSetCount; }
    int backupRuleSetCount() const { return m_ruleSetCount; }
    int progressDone() const { return m_progressDone; }
    int progressTotal() const { return m_progressTotal; }

    // Asks the server what this account has stored, then merges/links/syncs
    // as the class comment describes. Call on startup; sign-ins, saves and
    // retries after a failure call it by themselves.
    Q_INVOKABLE void refreshStatus();
    // Tries again now after a failure, instead of waiting for the backoff.
    Q_INVOKABLE void retry();
    // Deletes the account's backup from the server, unlinks this device and
    // turns `enabled` off.
    Q_INVOKABLE void deleteBackup();

    static CloudBackup* create(QQmlEngine* engine, QJSEngine*);

signals:
    void stateChanged();
    void statusChanged();
    void progressChanged();
    // A backup was merged into this device's sets; `added` word/rule sets
    // came from it (0 if all of them were already here).
    void restoreFinished(int added);
    // A sync was just refused because the sets don't fit (neededBytes >
    // limitBytes), after the previous one did — so once per stretch of being
    // over, not once per save.
    void backupFull();

private:
    enum class Job { None, Status, Sync, Restore, Delete };
    using Done = std::function<void(int status, const QByteArray& body, QNetworkReply* reply)>;

    void attach(AppController* app, FirebaseAiHelper* auth);
    void onDataSaved();
    void onSignedInChanged();

    void startJob(Job job);
    // `retryable`: a later attempt might succeed (network trouble), unlike
    // e.g. a full backup, which only an edit can fix — and edits sync anyway.
    void finishJob(const QString& error = {}, bool retryable = true);
    void link();
    void unlink();
    void applyUsage(const QJsonObject& payload);

    // POSTs ?action=<action> (plus `query`) to set_backup with the shared
    // session's ID token; `done` gets the HTTP status (0 if none) and body.
    void call(const QString& action, const QUrlQuery& query, const QByteArray& body,
              const QByteArray& contentType, int timeoutMs, Done done);
    QString messageFor(int status, const QByteArray& body, QNetworkReply* reply) const;
    static bool isRetryable(int status, const QByteArray& body);
    // Ends a sync that the server refused with `status`/`body`.
    void failSync(int status, const QByteArray& body, QNetworkReply* reply);
    void setNeededBytes(qint64 bytes);

    void runSync(bool force);
    void uploadNextMedia();
    void uploadIndex();
    void restore();
    void downloadNextMedia();
    void applyRestore();

    BackupIndex::Snapshot buildSnapshot();
    QString cachedHash(const QString& localPath, qint64* size);
    void loadHashCache();
    void saveHashCache();
    static QString mediaDir();

    AppController* m_app = nullptr;
    FirebaseAiHelper* m_auth = nullptr;
    QNetworkAccessManager* m_nam;
    QTimer m_debounce;
    QTimer m_retry;
    int m_failures = 0;

    Job m_job = Job::None;
    QString m_error;

    bool m_statusKnown = false;
    bool m_backupExists = false;
    qint64 m_usedBytes = 0;
    qint64 m_limitBytes = 100LL * 1024 * 1024;
    qint64 m_neededBytes = 0;
    QString m_lastBackupAt;
    int m_wordSetCount = 0;
    int m_ruleSetCount = 0;
    int m_progressDone = 0;
    int m_progressTotal = 0;

    // In-flight sync.
    BackupIndex::Snapshot m_snapshot;
    QByteArray m_indexBytes;
    QString m_indexDigest;
    QStringList m_pending;     // media hashes still to upload/download
    bool m_savedDuringSync = false;
    bool m_syncAgain = false;

    // In-flight restore.
    QJsonObject m_restoreIndex;
    QHash<QString, BackupIndex::MediaFile> m_restoreMedia;

    struct HashEntry { qint64 size; qint64 mtime; QString hash; };
    QHash<QString, HashEntry> m_hashCache;
    bool m_hashCacheLoaded = false;
    bool m_hashCacheDirty = false;
};
