#include "backupIndex.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QPair>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>

namespace BackupIndex {
namespace {

bool isRemote(const QString& path) {
    return path.startsWith(QLatin1String("http://"), Qt::CaseInsensitive)
        || path.startsWith(QLatin1String("https://"), Qt::CaseInsensitive);
}

bool isReference(const QString& path) {
    return path.startsWith(QLatin1String(kRefScheme));
}

QString toLocalPath(const QString& urlOrPath) {
    const QUrl url(urlOrPath);
    return url.isLocalFile() ? url.toLocalFile() : urlOrPath;
}

QString normalizedExt(const QString& localPath) {
    static const QRegularExpression valid(QStringLiteral("^[a-z0-9]{1,8}$"));
    const QString ext = QFileInfo(localPath).suffix().toLower();
    return valid.match(ext).hasMatch() ? ext : QStringLiteral("bin");
}

// Applies `fn` to every media path in a wordsets.json root and a
// rulesets.json root, replacing each with what it returns.
void rewriteMedia(QJsonObject& words, QJsonObject& rules,
                  const std::function<QString(const QString&)>& fn) {
    QJsonArray wordSets = words.value(QLatin1String("sets")).toArray();
    for (qsizetype s = 0; s < wordSets.size(); ++s) {
        QJsonObject set = wordSets.at(s).toObject();
        QJsonArray list = set.value(QLatin1String("words")).toArray();
        for (qsizetype w = 0; w < list.size(); ++w) {
            QJsonObject word = list.at(w).toObject();
            for (const auto key : {QLatin1String("imagePath"), QLatin1String("audioPath")}) {
                const QString path = word.value(key).toString();
                if (!path.isEmpty())
                    word[key] = fn(path);
            }
            list[w] = word;
        }
        set[QLatin1String("words")] = list;
        wordSets[s] = set;
    }
    if (words.contains(QLatin1String("sets")))
        words[QLatin1String("sets")] = wordSets;

    QJsonArray ruleSets = rules.value(QLatin1String("sets")).toArray();
    for (qsizetype s = 0; s < ruleSets.size(); ++s) {
        QJsonObject set = ruleSets.at(s).toObject();
        QJsonObject theory = set.value(QLatin1String("theory")).toObject();
        QJsonArray blocks = theory.value(QLatin1String("blocks")).toArray();
        for (qsizetype b = 0; b < blocks.size(); ++b) {
            QJsonObject block = blocks.at(b).toObject();
            const QString kind = block.value(QLatin1String("kind")).toString();
            if (kind != QLatin1String("image") && kind != QLatin1String("audio"))
                continue;
            const QString path = block.value(QLatin1String("value")).toString();
            if (!path.isEmpty())
                block[QLatin1String("value")] = fn(path);
            blocks[b] = block;
        }
        if (theory.contains(QLatin1String("blocks"))) {
            theory[QLatin1String("blocks")] = blocks;
            set[QLatin1String("theory")] = theory;
        }
        ruleSets[s] = set;
    }
    if (rules.contains(QLatin1String("sets")))
        rules[QLatin1String("sets")] = ruleSets;
}

}  // namespace

bool isValidHash(const QString& s) {
    static const QRegularExpression re(QStringLiteral("^[0-9a-f]{64}$"));
    return re.match(s).hasMatch();
}

QString mediaFileName(const QString& sha256, const QString& ext) {
    return sha256 + QLatin1Char('.') + ext;
}

QString sha256OfFile(const QString& localPath, qint64* size) {
    QFile f(localPath);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&f))
        return {};
    if (size)
        *size = f.size();
    return QString::fromLatin1(hash.result().toHex());
}

Snapshot build(const QJsonObject& wordsIn, const QJsonObject& rulesIn, const Hasher& hasher) {
    Snapshot snap;
    QJsonObject words = wordsIn;
    QJsonObject rules = rulesIn;
    QHash<QString, QString> refByPath;  // the same file referenced twice is hashed once

    rewriteMedia(words, rules, [&](const QString& path) -> QString {
        if (isRemote(path) || isReference(path))
            return path;
        const auto cached = refByPath.constFind(path);
        if (cached != refByPath.constEnd())
            return *cached;
        const QString local = toLocalPath(path);
        qint64 size = 0;
        const QString hash = hasher(local, &size);
        if (!isValidHash(hash))
            return path;
        const QString ext = normalizedExt(local);
        snap.media.insert(hash, MediaFile{local, size, ext});
        const QString ref = QLatin1String(kRefScheme) + mediaFileName(hash, ext);
        refByPath.insert(path, ref);
        return ref;
    });

    QJsonObject table;
    for (auto it = snap.media.cbegin(); it != snap.media.cend(); ++it)
        table[it.key()] = QJsonObject{{QStringLiteral("size"), it->size}, {QStringLiteral("ext"), it->ext}};

    snap.index = QJsonObject{
        {QStringLiteral("format"), kFormat},
        {QStringLiteral("words"), words},
        {QStringLiteral("rules"), rules},
        {QStringLiteral("media"), table},
    };
    return snap;
}

QHash<QString, MediaFile> mediaTable(const QJsonObject& index) {
    static const QRegularExpression validExt(QStringLiteral("^[a-z0-9]{1,8}$"));
    QHash<QString, MediaFile> out;
    const QJsonObject table = index.value(QLatin1String("media")).toObject();
    for (auto it = table.begin(); it != table.end(); ++it) {
        const QJsonObject info = it.value().toObject();
        const QString ext = info.value(QLatin1String("ext")).toString();
        if (!isValidHash(it.key()) || !validExt.match(ext).hasMatch())
            continue;
        out.insert(it.key(), MediaFile{QString(), info.value(QLatin1String("size")).toInteger(), ext});
    }
    return out;
}

Restored resolve(const QJsonObject& index, const QString& mediaDir) {
    Restored out;
    out.words = index.value(QLatin1String("words")).toObject();
    out.rules = index.value(QLatin1String("rules")).toObject();
    const auto table = mediaTable(index);
    const QString dir = QDir::cleanPath(mediaDir);

    rewriteMedia(out.words, out.rules, [&](const QString& path) -> QString {
        if (!isReference(path))
            return path;
        const QString name = path.mid(qsizetype(qstrlen(kRefScheme)));
        const QString hash = name.section(QLatin1Char('.'), 0, 0);
        const auto it = table.constFind(hash);
        // Rebuilt from the table rather than trusting the reference's own
        // text, so nothing in an index can point outside mediaDir.
        if (it == table.constEnd() || name != mediaFileName(hash, it->ext))
            return {};
        return QUrl::fromLocalFile(dir + QLatin1Char('/') + mediaFileName(hash, it->ext)).toString();
    });
    return out;
}

namespace {
using FolderName = QPair<QString, QString>;

QString folderOf(const QJsonObject& set) {
    return set.value(QLatin1String("folderPath")).toString();
}

QString nameOf(const QJsonObject& set) {
    return set.value(QLatin1String("name")).toString();
}

// Merges one kind of set (word sets or rule sets). `localRefSets` is
// `localSets` with media paths turned into references (same order), so it
// can be compared with the backup's sets, which are in reference form too.
// Returns, per folder, the old → new name of every backup set added under
// a different name; `skipped` gets the (folder, name) of backup sets that
// were already here.
QHash<QString, QHash<QString, QString>> mergeSets(QJsonArray& localSets, const QJsonArray& localRefSets,
                                                  const QJsonArray& backupRefSets,
                                                  const QJsonArray& backupResolvedSets,
                                                  const QString& suffix, int& added,
                                                  QSet<FolderName>& skipped) {
    QHash<FolderName, int> localIndex;
    QSet<FolderName> taken;
    for (int i = 0; i < localSets.size(); ++i) {
        const QJsonObject s = localSets.at(i).toObject();
        localIndex.insert({folderOf(s), nameOf(s)}, i);
        taken.insert({folderOf(s), nameOf(s)});
    }
    // The backup's own names are reserved too, so renaming "A" to
    // "A (backup)" can't collide with a backup set already called that.
    for (const auto& v : backupRefSets) {
        const QJsonObject s = v.toObject();
        taken.insert({folderOf(s), nameOf(s)});
    }

    QHash<QString, QHash<QString, QString>> renamed;
    for (int i = 0; i < backupRefSets.size() && i < backupResolvedSets.size(); ++i) {
        const QJsonObject ref = backupRefSets.at(i).toObject();
        QJsonObject set = backupResolvedSets.at(i).toObject();
        const QString folder = folderOf(ref), name = nameOf(ref);
        if (name.isEmpty())
            continue;
        const auto local = localIndex.constFind({folder, name});
        if (local == localIndex.constEnd()) {
            localSets.append(set);
            ++added;
            continue;
        }
        if (localRefSets.at(*local).toObject() == ref) {
            skipped.insert({folder, name});
            continue;
        }
        QString newName = name + suffix;
        for (int n = 2; taken.contains({folder, newName}); ++n)
            newName = name + suffix + QLatin1Char(' ') + QString::number(n);
        taken.insert({folder, newName});
        set[QStringLiteral("name")] = newName;
        localSets.append(set);
        renamed[folder].insert(name, newName);
        ++added;
    }
    return renamed;
}
}  // namespace

Merged merge(const QJsonObject& localWords, const QJsonObject& localRules, const QJsonObject& localIndex,
             const QJsonObject& backupIndex, const QString& mediaDir, const QString& suffix) {
    const Restored backup = resolve(backupIndex, mediaDir);
    const QJsonObject backupRefWords = backupIndex.value(QLatin1String("words")).toObject();
    const QJsonObject backupRefRules = backupIndex.value(QLatin1String("rules")).toObject();
    const QJsonObject localRefWords = localIndex.value(QLatin1String("words")).toObject();
    const QJsonObject localRefRules = localIndex.value(QLatin1String("rules")).toObject();
    const QString setsKey = QStringLiteral("sets");

    Merged out;
    out.words = localWords;
    out.rules = localRules;
    if (!out.words.contains(QLatin1String("version")) && backup.words.contains(QLatin1String("version")))
        out.words[QStringLiteral("version")] = backup.words.value(QLatin1String("version"));
    if (!out.rules.contains(QLatin1String("version")) && backup.rules.contains(QLatin1String("version")))
        out.rules[QStringLiteral("version")] = backup.rules.value(QLatin1String("version"));

    QSet<FolderName> skippedWords, skippedRules;
    QJsonArray wordSets = out.words.value(setsKey).toArray();
    const auto renamedWords = mergeSets(wordSets, localRefWords.value(setsKey).toArray(),
                                        backupRefWords.value(setsKey).toArray(),
                                        backup.words.value(setsKey).toArray(), suffix, out.added, skippedWords);
    out.words[setsKey] = wordSets;

    QJsonArray ruleSets = out.rules.value(setsKey).toArray();
    const auto renamedRules = mergeSets(ruleSets, localRefRules.value(setsKey).toArray(),
                                        backupRefRules.value(setsKey).toArray(),
                                        backup.rules.value(setsKey).toArray(), suffix, out.added, skippedRules);
    out.rules[setsKey] = ruleSets;

    // Libraries: the backup's folders (including empty ones) and its order
    // for the sets it brought, after whatever this device already has.
    const QLatin1String setPrefix("set:"), rulePrefix("ruleset:");
    QJsonObject order = out.words.value(QLatin1String("order")).toObject();
    const QJsonObject backupOrder = backup.words.value(QLatin1String("order")).toObject();
    for (auto it = backupOrder.begin(); it != backupOrder.end(); ++it) {
        const QString folder = it.key();
        QJsonArray list = order.value(folder).toArray();
        for (const auto& v : it.value().toArray()) {
            QString key = v.toString();
            if (key.startsWith(setPrefix)) {
                const QString name = key.mid(setPrefix.size());
                key = setPrefix + renamedWords.value(folder).value(name, name);
            } else if (key.startsWith(rulePrefix)) {
                const QString name = key.mid(rulePrefix.size());
                key = rulePrefix + renamedRules.value(folder).value(name, name);
            }
            if (!list.contains(key))
                list.append(key);
        }
        order[folder] = list;
    }
    out.words[QStringLiteral("order")] = order;
    return out;
}

}  // namespace BackupIndex
