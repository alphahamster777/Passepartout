#include "backupIndex.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

namespace {
QString sha(const QByteArray& data) {
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

QString writeFile(const QString& path, const QByteArray& data) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    f.open(QIODevice::WriteOnly);
    f.write(data);
    return path;
}

QJsonObject wordsRoot(const QJsonArray& words) {
    return QJsonObject{
        {"version", 2},
        {"sets", QJsonArray{QJsonObject{{"name", "Kitchen"}, {"folderPath", "Home"}, {"words", words}}}},
        {"order", QJsonObject{{"", QJsonArray{"folder:Home"}}, {"Home", QJsonArray{"set:Kitchen", "ruleset:Verbs"}}}},
    };
}

QJsonObject word(const QString& expr, const QString& image, const QString& audio = {}) {
    return QJsonObject{{"expression", expr}, {"hint", expr}, {"imagePath", image}, {"audioPath", audio},
                       {"exprLangID", 3}, {"hintLangID", 0}, {"exampleUsage", ""}};
}

QJsonObject rulesRoot(const QJsonArray& blocks) {
    return QJsonObject{
        {"version", 1},
        {"sets", QJsonArray{QJsonObject{{"name", "Verbs"}, {"folderPath", "Home"},
                                        {"theory", QJsonObject{{"blocks", blocks}}},
                                        {"questions", QJsonArray{QJsonObject{{"type", "gap"}, {"text", "I ___"}}}}}}},
    };
}

QJsonObject firstWord(const QJsonObject& words, int i) {
    return words["sets"].toArray()[0].toObject()["words"].toArray()[i].toObject();
}

QJsonObject firstBlock(const QJsonObject& rules, int i) {
    return rules["sets"].toArray()[0].toObject()["theory"].toObject()["blocks"].toArray()[i].toObject();
}
}  // namespace

class TestBackupIndex : public QObject {
    Q_OBJECT
private slots:
    void roundTripsMediaThroughHashes() {
        QTemporaryDir src, dest;
        const QByteArray jpg = "fake jpeg bytes", m4a = "fake audio", png = "fake png";
        const QString img = writeFile(src.filePath("photos/a.JPG"), jpg);
        const QString aud = writeFile(src.filePath("recordings/r.m4a"), m4a);
        const QString theoryImg = writeFile(src.filePath("free_images/t.png"), png);

        const QJsonObject words = wordsRoot({
            word("fork", QUrl::fromLocalFile(img).toString(), aud),
            word("spoon", "https://example.com/spoon.jpg"),
            word("knife", QUrl::fromLocalFile(img).toString()),  // same photo again
            word("plate", src.filePath("photos/deleted.jpg")),   // file gone
        });
        const QJsonObject rules = rulesRoot({
            QJsonObject{{"kind", "text"}, {"value", "**bold** text"}},
            QJsonObject{{"kind", "image"}, {"value", QUrl::fromLocalFile(theoryImg).toString()}, {"imgHeight", 120}},
        });

        const auto snap = BackupIndex::build(words, rules, [](const QString& p, qint64* size) {
            return BackupIndex::sha256OfFile(p, size);
        });

        QCOMPARE(snap.media.size(), 3);
        QCOMPARE(snap.media.value(sha(jpg)).ext, QStringLiteral("jpg"));
        QCOMPARE(snap.media.value(sha(jpg)).size, qint64(jpg.size()));
        QCOMPARE(snap.media.value(sha(m4a)).localPath, aud);

        const QJsonObject idxWords = snap.index["words"].toObject();
        QCOMPARE(firstWord(idxWords, 0)["imagePath"].toString(), "ppbackup:" + sha(jpg) + ".jpg");
        QCOMPARE(firstWord(idxWords, 0)["audioPath"].toString(), "ppbackup:" + sha(m4a) + ".m4a");
        QCOMPARE(firstWord(idxWords, 1)["imagePath"].toString(), QStringLiteral("https://example.com/spoon.jpg"));
        QCOMPARE(firstWord(idxWords, 2)["imagePath"].toString(), "ppbackup:" + sha(jpg) + ".jpg");
        QCOMPARE(firstWord(idxWords, 3)["imagePath"].toString(), src.filePath("photos/deleted.jpg"));
        QCOMPARE(firstBlock(snap.index["rules"].toObject(), 1)["value"].toString(), "ppbackup:" + sha(png) + ".png");
        QCOMPARE(snap.index["media"].toObject().size(), 3);

        // Survives serialization, as it would going to the server and back.
        const QJsonObject index = QJsonDocument::fromJson(QJsonDocument(snap.index).toJson()).object();
        for (auto it = snap.media.cbegin(); it != snap.media.cend(); ++it) {
            QFile f(it->localPath);
            QVERIFY(f.open(QIODevice::ReadOnly));
            writeFile(dest.filePath(BackupIndex::mediaFileName(it.key(), it->ext)), f.readAll());
        }
        const auto restored = BackupIndex::resolve(index, dest.path());

        const QString restoredImg = QUrl(firstWord(restored.words, 0)["imagePath"].toString()).toLocalFile();
        QFile rf(restoredImg);
        QVERIFY(rf.open(QIODevice::ReadOnly));
        QCOMPARE(rf.readAll(), jpg);
        QVERIFY(restoredImg.startsWith(dest.path()));
        QCOMPARE(firstWord(restored.words, 1)["imagePath"].toString(), QStringLiteral("https://example.com/spoon.jpg"));
        QCOMPARE(QUrl(firstBlock(restored.rules, 1)["value"].toString()).toLocalFile(),
                 dest.filePath(sha(png) + ".png"));

        // Everything besides media paths comes back untouched.
        QCOMPARE(restored.words["order"], words["order"]);
        QCOMPARE(restored.words["sets"].toArray()[0].toObject()["folderPath"].toString(), QStringLiteral("Home"));
        QCOMPARE(firstBlock(restored.rules, 0), firstBlock(rules, 0));
        QCOMPARE(firstBlock(restored.rules, 1)["imgHeight"].toInt(), 120);
        QCOMPARE(restored.rules["sets"].toArray()[0].toObject()["questions"], rules["sets"].toArray()[0].toObject()["questions"]);
    }

    void hostileReferencesResolveToNothing() {
        const QString h = QString(64, QLatin1Char('a'));
        const QJsonObject index{
            {"format", 1},
            {"words", wordsRoot({
                word("listed", "ppbackup:" + h + ".jpg"),
                word("traversal", "ppbackup:../../wordsets.json"),
                word("unlisted", "ppbackup:" + QString(64, QLatin1Char('b')) + ".jpg"),
                word("wrong ext", "ppbackup:" + h + ".png"),
            })},
            {"rules", QJsonObject{}},
            {"media", QJsonObject{
                {h, QJsonObject{{"size", 3}, {"ext", "jpg"}}},
                {"../evil", QJsonObject{{"size", 3}, {"ext", "jpg"}}},
                {QString(64, QLatin1Char('c')), QJsonObject{{"size", 3}, {"ext", "../x"}}},
            }},
        };
        QCOMPARE(BackupIndex::mediaTable(index).size(), 1);

        const auto restored = BackupIndex::resolve(index, "/data/backup_media");
        QCOMPARE(QUrl(firstWord(restored.words, 0)["imagePath"].toString()).toLocalFile(),
                 "/data/backup_media/" + h + ".jpg");
        QCOMPARE(firstWord(restored.words, 1)["imagePath"].toString(), QString());
        QCOMPARE(firstWord(restored.words, 2)["imagePath"].toString(), QString());
        QCOMPARE(firstWord(restored.words, 3)["imagePath"].toString(), QString());
    }

    void oddExtensionsBecomeBin() {
        QTemporaryDir src;
        const QString weird = writeFile(src.filePath("noext"), "x");
        const QString longExt = writeFile(src.filePath("a.verylongextension"), "y");
        const auto snap = BackupIndex::build(wordsRoot({word("a", weird), word("b", longExt)}), {},
                                             [](const QString& p, qint64* size) {
            return BackupIndex::sha256OfFile(p, size);
        });
        for (const auto& m : snap.media)
            QCOMPARE(m.ext, QStringLiteral("bin"));
    }

    void emptyDataBuildsAValidIndex() {
        const auto snap = BackupIndex::build({}, {}, [](const QString&, qint64*) { return QString(); });
        QVERIFY(snap.media.isEmpty());
        QVERIFY(snap.index["words"].isObject());
        QVERIFY(snap.index["rules"].isObject());
        QCOMPARE(snap.index["format"].toInt(), BackupIndex::kFormat);
    }
    void mergeAddsSkipsAndRenames() {
        QTemporaryDir localDir, mediaDir;
        const QByteArray jpg = "same photo";
        const QString localImg = writeFile(localDir.filePath("photos/a.jpg"), jpg);
        auto hasher = [](const QString& p, qint64* size) { return BackupIndex::sha256OfFile(p, size); };

        auto wordsWith = [](const QJsonArray& sets, const QJsonObject& order) {
            return QJsonObject{{"version", 2}, {"sets", sets}, {"order", order}};
        };
        auto set = [](const QString& name, const QString& folder, const QJsonArray& words) {
            return QJsonObject{{"name", name}, {"folderPath", folder}, {"words", words}};
        };

        // The backup, as another device would have uploaded it: the same
        // photo stored elsewhere, so only its hash matches.
        QTemporaryDir otherDevice;
        const QString otherImg = writeFile(otherDevice.filePath("x/b.jpg"), jpg);
        const QJsonObject backupWords = wordsWith(
            {set("Kitchen", "Home", {word("fork", otherImg)}),          // identical to local
             set("Garden", "Home", {word("rake", "")}),                 // differs from local
             set("Garden (backup)", "Home", {word("hoe", "")}),         // backup's own name
             set("Travel", "", {word("ticket", "")}),                   // only in the backup
             set("Empty folder set", "Old/Sub", {})},
            QJsonObject{{"", QJsonArray{"folder:Home", "set:Travel", "folder:Old"}},
                        {"Home", QJsonArray{"set:Kitchen", "set:Garden", "set:Garden (backup)", "ruleset:Verbs"}},
                        {"Old", QJsonArray{"folder:Old/Sub"}},
                        {"Old/Sub", QJsonArray{"set:Empty folder set"}}});
        const QJsonObject backupRules = rulesRoot({QJsonObject{{"kind", "text"}, {"value", "backup"}}});
        const QJsonObject backupIndex = QJsonDocument::fromJson(
            QJsonDocument(BackupIndex::build(backupWords, backupRules, hasher).index).toJson()).object();

        const QJsonObject localWords = wordsWith(
            {set("Kitchen", "Home", {word("fork", QUrl::fromLocalFile(localImg).toString())}),
             set("Garden", "Home", {word("shovel", "")}),
             set("New here", "", {})},
            QJsonObject{{"", QJsonArray{"set:New here", "folder:Home"}},
                        {"Home", QJsonArray{"set:Garden", "set:Kitchen"}}});
        const QJsonObject localRules = rulesRoot({QJsonObject{{"kind", "text"}, {"value", "local"}}});
        const QJsonObject localIndex = BackupIndex::build(localWords, localRules, hasher).index;

        const auto merged = BackupIndex::merge(localWords, localRules, localIndex, backupIndex,
                                               mediaDir.path(), " (backup)");

        QStringList names;
        for (const auto& v : merged.words["sets"].toArray())
            names << v.toObject()["folderPath"].toString() + "/" + v.toObject()["name"].toString();
        // Local sets first and untouched; Kitchen skipped; Garden renamed past
        // the backup's own "Garden (backup)".
        QCOMPARE(names, (QStringList{"Home/Kitchen", "Home/Garden", "/New here", "Home/Garden (backup) 2",
                                     "Home/Garden (backup)", "/Travel", "Old/Sub/Empty folder set"}));
        QCOMPARE(merged.words["sets"].toArray()[1].toObject()["words"].toArray()[0].toObject()["expression"].toString(),
                 QStringLiteral("shovel"));
        QCOMPARE(firstWord(merged.words, 0)["imagePath"].toString(), QUrl::fromLocalFile(localImg).toString());
        // The rule set "Verbs" differs → renamed too.
        const QJsonArray rules = merged.rules["sets"].toArray();
        QCOMPARE(rules.size(), 2);
        QCOMPARE(rules[1].toObject()["name"].toString(), QStringLiteral("Verbs (backup)"));
        QCOMPARE(merged.added, 5);

        const QJsonObject order = merged.words["order"].toObject();
        QCOMPARE(order[""].toArray(), (QJsonArray{"set:New here", "folder:Home", "set:Travel", "folder:Old"}));
        QCOMPARE(order["Home"].toArray(),
                 (QJsonArray{"set:Garden", "set:Kitchen", "set:Garden (backup) 2", "set:Garden (backup)",
                             "ruleset:Verbs (backup)"}));
        QCOMPARE(order["Old/Sub"].toArray(), (QJsonArray{"set:Empty folder set"}));
    }

    void mergeIntoEmptyDeviceIsARestore() {
        QTemporaryDir src, mediaDir;
        const QByteArray png = "png";
        const QString img = writeFile(src.filePath("p.png"), png);
        auto hasher = [](const QString& p, qint64* size) { return BackupIndex::sha256OfFile(p, size); };
        const QJsonObject words = wordsRoot({word("fork", img)});
        const QJsonObject rules = rulesRoot({});
        const QJsonObject backupIndex = BackupIndex::build(words, rules, hasher).index;

        const auto merged = BackupIndex::merge({}, {}, BackupIndex::build({}, {}, hasher).index, backupIndex,
                                               mediaDir.path(), " (backup)");
        QCOMPARE(merged.added, 2);
        QCOMPARE(merged.words["version"].toInt(), 2);
        QCOMPARE(merged.rules["version"].toInt(), 1);
        QCOMPARE(merged.words["order"], words["order"]);
        QCOMPARE(QUrl(firstWord(merged.words, 0)["imagePath"].toString()).toLocalFile(),
                 mediaDir.filePath(sha(png) + ".png"));
    }

    void mergeOfIdenticalDataAddsNothing() {
        auto hasher = [](const QString& p, qint64* size) { return BackupIndex::sha256OfFile(p, size); };
        const QJsonObject words = wordsRoot({word("fork", "")});
        const QJsonObject rules = rulesRoot({QJsonObject{{"kind", "text"}, {"value", "x"}}});
        const QJsonObject index = BackupIndex::build(words, rules, hasher).index;
        const auto merged = BackupIndex::merge(words, rules, index, index, "/m", " (backup)");
        QCOMPARE(merged.added, 0);
        QCOMPARE(merged.words, words);
        QCOMPARE(merged.rules, rules);
    }
};

QTEST_GUILESS_MAIN(TestBackupIndex)
#include "tst_backupindex.moc"
