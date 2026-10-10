#include "appController.h"
#include "recSetManager.h"
#include "ruleSetManager.h"

#include <private/qzipreader_p.h>
#include <private/qzipwriter_p.h>

#include <QDirIterator>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

namespace {
QVariantMap word(const QString& expression, const QString& imagePath = {}, const QString& audioPath = {}) {
    return {
        {"languageFrom", 3}, {"languageTo", 0},
        {"expression", expression}, {"hint", expression + " (hint)"},
        {"imagePath", imagePath}, {"audioPath", audioPath},
        {"exampleUsage", QString()},
    };
}

QString writeFile(const QString& path, const QByteArray& data) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return {};
    f.write(data);
    return path;
}

QString appData() {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
}

// Every file under AppDataLocation's parent that isn't media extracted into
// an import_cache/<id>/media/ directory.
QStringList filesOutsideImportMedia() {
    static const QRegularExpression extracted(QStringLiteral("/import_cache/[^/]+/media/[^/]+$"));
    QStringList out;
    QDirIterator it(QFileInfo(appData()).absolutePath(), QDir::Files | QDir::Hidden,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (path.startsWith(appData()) && !extracted.match(path).hasMatch())
            out << path;
        else if (!path.startsWith(appData()) && path.contains(QLatin1String("ESCAPE")))
            out << path;
    }
    return out;
}

QStringList zipEntries(const QString& zipPath) {
    QStringList out;
    for (const auto& e : QZipReader(zipPath).fileInfoList())
        out << e.filePath;
    return out;
}
}

class TestSetStorage : public QObject {
    Q_OBJECT
    QTemporaryDir m_tmp;

private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QVERIFY(m_tmp.isValid());
    }

    void init() {
        QDir(appData()).removeRecursively();
        QDir().mkpath(appData());
    }

    void jsonRoundTrip() {
        RecSetManager a;
        QCOMPARE(a.createRecSet("Kitchen", "Spanish"), 0);
        a.addRecToRecSetAt(0, word("la cuchara"));
        a.addRecToRecSetAt(0, word("el tenedor", "https://example.com/fork.jpg"));
        const QString path = m_tmp.filePath("wordsets.json");
        QVERIFY(a.saveAllToJson(path));

        RecSetManager b;
        QVERIFY(b.loadFromJson(path));
        QCOMPARE(b.getAllRecSets().size(), 1);
        const RecSet& rs = b.getAllRecSets().first();
        QCOMPARE(rs.getSetName(), QStringLiteral("Kitchen"));
        QCOMPARE(rs.getFolderPath(), QStringLiteral("Spanish"));
        QCOMPARE(rs.getWordCount(), 2);
        QCOMPARE(rs.getWordAt(1).getImagePath(), QStringLiteral("https://example.com/fork.jpg"));
    }

    void saveLeavesNoTempFiles() {
        RecSetManager m;
        m.createRecSet("A");
        const QString dir = m_tmp.filePath("atomic");
        QDir().mkpath(dir);
        QVERIFY(m.saveAllToJson(dir + "/wordsets.json"));
        QVERIFY(m.saveAllToJson(dir + "/wordsets.json"));
        QCOMPARE(QDir(dir).entryList(QDir::Files), QStringList{"wordsets.json"});
    }

    void zipRoundTrip_embedsLocalMedia() {
        const QString img = writeFile(m_tmp.filePath("src/spoon.jpg"), "JPEGDATA");
        RecSetManager m;
        m.createRecSet("Kitchen");
        m.addRecToRecSetAt(0, word("la cuchara", QUrl::fromLocalFile(img).toString()));
        m.addRecToRecSetAt(0, word("el tenedor", "https://example.com/fork.jpg"));
        const QString zipPath = m_tmp.filePath("kitchen.ppset");
        QVERIFY(m.exportSetToZip(0, zipPath));

        const QVariantMap result = m.readSetFromZip(zipPath);
        QCOMPARE(result.value("name").toString(), QStringLiteral("Kitchen"));
        const auto words = result.value("words").toList();
        QCOMPARE(words.size(), 2);

        const QString importedImg = QUrl(words.at(0).toMap().value("imagePath").toString()).toLocalFile();
        QVERIFY2(importedImg.startsWith(appData() + "/import_cache/"), qPrintable(importedImg));
        QFile f(importedImg);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll(), QByteArray("JPEGDATA"));
        QCOMPARE(words.at(1).toMap().value("imagePath").toString(), QStringLiteral("https://example.com/fork.jpg"));
    }

    void resolveImportedMedia_data() {
        QTest::addColumn<QString>("manifestPath");
        QTest::addColumn<bool>("accepted");
        QTest::newRow("empty") << "" << true;
        QTest::newRow("https") << "https://example.com/a.jpg" << true;
        QTest::newRow("media") << "media/img_0.jpg" << true;
        QTest::newRow("traversal") << "media/../../wordsets.json" << false;
        QTest::newRow("absolute") << "/data/data/app/files/wordsets.json" << false;
        QTest::newRow("file url") << "file:///etc/passwd" << false;
        QTest::newRow("relative outside media") << "../secret.json" << false;
    }
    void resolveImportedMedia() {
        QFETCH(QString, manifestPath);
        QFETCH(bool, accepted);
        const QString base = m_tmp.filePath("cache/abc/");
        const QString resolved = RecSetManager::resolveImportedMedia(base, manifestPath);
        if (!accepted) {
            QVERIFY2(resolved.isEmpty(), qPrintable(resolved));
        } else if (manifestPath.startsWith("media/")) {
            QCOMPARE(QUrl(resolved).toLocalFile(), QDir::cleanPath(base + manifestPath));
        } else {
            QCOMPARE(resolved, manifestPath);
        }
    }

    // A crafted .ppset must not be able to write outside its import_cache
    // directory, nor make the imported set reference the app's own files.
    void wordSetZip_rejectsPathTraversal() {
        const QString zipPath = m_tmp.filePath("evil.ppset");
        {
            QZipWriter zip(zipPath);
            zip.addFile("manifest.json", R"({"version":1,"name":"Evil","words":[
                {"expression":"a","imagePath":"media/../../../wordsets.json","audioPath":"/etc/passwd"},
                {"expression":"b","imagePath":"media/ok.jpg"}]})");
            zip.addFile("media/../../../wordsets.json", "OVERWRITTEN");
            zip.addFile("media/../../../../ESCAPE.txt", "ESCAPED");
            zip.addFile("media/ok.jpg", "OK");
            zip.close();
        }
        QVERIFY(zipEntries(zipPath).contains("media/../../../wordsets.json"));
        RecSetManager m;
        const auto words = m.readSetFromZip(zipPath).value("words").toList();
        QCOMPARE(filesOutsideImportMedia(), QStringList{});
        QCOMPARE(words.size(), 2);
        QVERIFY(words.at(0).toMap().value("imagePath").toString().isEmpty());
        QVERIFY(words.at(0).toMap().value("audioPath").toString().isEmpty());
        QVERIFY(!words.at(1).toMap().value("imagePath").toString().isEmpty());
    }

    void ruleSetZip_rejectsPathTraversal() {
        const QString zipPath = m_tmp.filePath("evil-rules.ppset");
        {
            QZipWriter zip(zipPath);
            zip.addFile("manifest.json", R"({"version":1,"kind":"ruleset","name":"Evil",
                "theory":{"blocks":[{"kind":"image","value":"media/../../rulesets.json"},
                                    {"kind":"audio","value":"/data/x"},
                                    {"kind":"text","value":"plain text stays"}]},
                "questions":[]})");
            zip.addFile("media/../../rulesets.json", "OVERWRITTEN");
            zip.close();
        }
        QVERIFY(zipEntries(zipPath).contains("media/../../rulesets.json"));
        RuleSetManager m;
        QVERIFY(m.isRuleSetZip(zipPath));
        const auto blocks = m.readSetFromZip(zipPath).value("theory").toMap().value("blocks").toList();
        QCOMPARE(filesOutsideImportMedia(), QStringList{});
        QCOMPARE(blocks.size(), 3);
        QVERIFY(blocks.at(0).toMap().value("value").toString().isEmpty());
        QVERIFY(blocks.at(1).toMap().value("value").toString().isEmpty());
        QCOMPARE(blocks.at(2).toMap().value("value").toString(), QStringLiteral("plain text stays"));
    }

    void xmlImport_keepsOnlyUrlMedia() {
        const QString path = writeFile(m_tmp.filePath("legacy.xml"), R"(<?xml version="1.0"?>
            <RecSet name="Legacy">
              <Word><Expression>a</Expression><ImagePath>/data/data/app/files/wordsets.json</ImagePath>
                    <AudioPath>https://example.com/a.mp3</AudioPath></Word>
            </RecSet>)");
        RecSetManager m;
        const QVariantMap result = m.readSetFromXml(path);
        QCOMPARE(result.value("name").toString(), QStringLiteral("Legacy"));
        const auto w = result.value("words").toList().value(0).toMap();
        QVERIFY(w.value("imagePath").toString().isEmpty());
        QCOMPARE(w.value("audioPath").toString(), QStringLiteral("https://example.com/a.mp3"));
    }
    void pruneImportCache_keepsOnlyReferencedDirs() {
        const QString root = appData() + "/import_cache/";
        writeFile(root + "keepurl/media/img_0.jpg", "A");
        writeFile(root + "keeppath/media/aud_0.mp3", "B");
        writeFile(root + "orphan/media/img_0.jpg", "C");
        QDir().mkpath(root + "empty");

        const int removed = RecSetManager::pruneImportCache({
            QUrl::fromLocalFile(root + "keepurl/media/img_0.jpg").toString(),
            root + "keeppath/media/aud_0.mp3",
            "https://example.com/x.jpg", "",
        });
        QCOMPARE(removed, 2);
        QVERIFY(QFile::exists(root + "keepurl/media/img_0.jpg"));
        QVERIFY(QFile::exists(root + "keeppath/media/aud_0.mp3"));
        QVERIFY(!QDir(root + "orphan").exists());
        QVERIFY(!QDir(root + "empty").exists());
    }

    void mediaPaths_coverWordsAndRuleTheory() {
        RecSetManager words;
        words.createRecSet("A");
        words.addRecToRecSetAt(0, word("x", "file:///img.jpg", "file:///aud.mp3"));
        QVERIFY(words.mediaPaths().contains("file:///img.jpg"));
        QVERIFY(words.mediaPaths().contains("file:///aud.mp3"));

        RuleSetManager rules;
        rules.setRecSetManager(&words);
        words.setRuleSetManager(&rules);
        QCOMPARE(rules.createRuleSet("R", ""), 0);
        rules.setTheoryAt(0, {{"blocks", QVariantList{
            QVariantMap{{"kind", "text"}, {"value", "not a path"}},
            QVariantMap{{"kind", "image"}, {"value", "file:///theory.png"}},
        }}});
        QCOMPARE(rules.mediaPaths(), QStringList{"file:///theory.png"});
    }

    // An imported set's media survives an app restart; an abandoned import
    // doesn't.
    void appStartup_prunesOnlyUnreferencedImports() {
        const QString zipPath = m_tmp.filePath("startup.ppset");
        {
            QZipWriter zip(zipPath);
            zip.addFile("manifest.json", R"({"version":1,"name":"S","words":[{"expression":"a","imagePath":"media/a.jpg"}]})");
            zip.addFile("media/a.jpg", "A");
            zip.close();
        }
        QString savedImage;
        {
            AppController app(nullptr);
            const auto imported = app.recSetManager()->readSetFromZip(zipPath);
            app.recSetManager()->readSetFromZip(zipPath); // abandoned, never saved
            app.recSetManager()->createRecSet("S");
            app.recSetManager()->addRecToRecSetAt(0, imported.value("words").toList().first().toMap());
            savedImage = QUrl(imported.value("words").toList().first().toMap().value("imagePath").toString()).toLocalFile();
            app.saveData();
            QCOMPARE(QDir(appData() + "/import_cache").entryList(QDir::Dirs | QDir::NoDotAndDotDot).size(), 2);
        }
        AppController restarted(nullptr);
        QCOMPARE(QDir(appData() + "/import_cache").entryList(QDir::Dirs | QDir::NoDotAndDotDot).size(), 1);
        QVERIFY(QFile::exists(savedImage));
    }

    void appStartup_doesNotPruneWhenDataFileIsCorrupt() {
        writeFile(appData() + "/import_cache/maybeused/media/a.jpg", "A");
        writeFile(appData() + "/wordsets.json", "{ not json");
        AppController app(nullptr);
        QVERIFY(QFile::exists(appData() + "/import_cache/maybeused/media/a.jpg"));
    }
};

QTEST_GUILESS_MAIN(TestSetStorage)
#include "tst_setstorage.moc"
