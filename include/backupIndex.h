#pragma once

#include <QHash>
#include <QJsonObject>
#include <QString>

#include <functional>

// The cloud-backup snapshot format, shared by CloudBackup's upload and
// restore paths (and kept free of networking so it's unit-testable).
//
// An index is wordsets.json and rulesets.json exactly as AppController saves
// them, side by side, except that every *local* image/audio path in them is
// replaced by a "ppbackup:<sha256>.<ext>" reference, plus a table of the
// media those references point at:
//   { "format": 1,
//     "words": <wordsets.json root>, "rules": <rulesets.json root>,
//     "media": { "<sha256>": { "size": n, "ext": "jpg" }, ... } }
// Each media file is uploaded once, under its hash, by functions/backup.py —
// so editing a set doesn't re-upload its photos, and libraries/order/empty
// folders all come back on restore because the whole files do.
// Restoring merges them into the device's sets (see merge()).
//
// The media paths walked are the same ones RecSetManager::mediaPaths() and
// RuleSetManager::mediaPaths() report: a word's imagePath/audioPath, and an
// image/audio theory block's value. Keep the three in sync.
namespace BackupIndex {

inline constexpr int kFormat = 1;
inline constexpr auto kRefScheme = "ppbackup:";

struct MediaFile {
    QString localPath;  // where it is on this device
    qint64 size = 0;
    QString ext;        // lower-case, [a-z0-9]{1,8}, or "bin"
};

struct Snapshot {
    QJsonObject index;
    QHash<QString, MediaFile> media;  // sha256 hex → file
};

// Returns the file's sha256 (lower-case hex) and sets *size, or returns ""
// if it can't be read. Injected so CloudBackup can cache hashes and tests
// don't need real files.
using Hasher = std::function<QString(const QString& localPath, qint64* size)>;

// An http(s) URL or empty path is left alone; a local path or file:// URL
// that `hash` can read becomes a reference; one it can't read (deleted
// file) is kept as-is, the same broken path it already was.
Snapshot build(const QJsonObject& words, const QJsonObject& rules, const Hasher& hash);

// The inverse: every reference the index's media table lists becomes a
// file:// URL to <mediaDir>/<sha256>.<ext>; anything else that looks like a
// reference (malformed, or missing from the table) becomes "". Returns the
// words/rules roots ready to write back to wordsets.json/rulesets.json.
struct Restored {
    QJsonObject words;
    QJsonObject rules;
};
Restored resolve(const QJsonObject& index, const QString& mediaDir);

// The index's media table as sha256 → MediaFile (localPath left empty),
// skipping malformed entries.
QHash<QString, MediaFile> mediaTable(const QJsonObject& index);

// "<sha256>.<ext>" — the file name a restored media file is stored under.
QString mediaFileName(const QString& sha256, const QString& ext);

// Adds the backup's sets to this device's instead of replacing them:
//  - a backup set with no local set of the same name in the same library is
//    added as it is;
//  - one identical to the local set of that name (media compared by hash)
//    is skipped;
//  - one that differs is added as "<name><suffix>", or "<name><suffix> 2"
//    and so on if that's taken too, so nothing local is overwritten.
// Libraries and their order are merged the same way: local first, then
// whatever the backup has that isn't here yet. Local sets keep their
// positions in the arrays, so indices into them stay valid.
// `localIndex` is build(localWords, localRules, ...).index — the local data
// in reference form, used for the comparison; media of added sets resolve
// into mediaDir as in resolve().
struct Merged {
    QJsonObject words;
    QJsonObject rules;
    int added = 0;  // word sets + rule sets added
};
Merged merge(const QJsonObject& localWords, const QJsonObject& localRules, const QJsonObject& localIndex,
             const QJsonObject& backupIndex, const QString& mediaDir, const QString& suffix);

bool isValidHash(const QString& s);

// The file's sha256 as lower-case hex, or "" if it can't be read.
QString sha256OfFile(const QString& localPath, qint64* size = nullptr);

}  // namespace BackupIndex
