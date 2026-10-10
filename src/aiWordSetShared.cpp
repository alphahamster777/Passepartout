#include "aiWordSetShared.h"

#include "languageHelper.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <algorithm>
#include <iterator>

namespace AiWordSetShared {

namespace {
// Mirrors functions/main.py's _UNSPACED_SCRIPT_RANGES: Thai, Lao, Myanmar,
// Khmer, Hiragana/Katakana, CJK ideographs (+ ext. A and compatibility).
constexpr char32_t kUnspacedScripts[][2] = {
    {0x0E00, 0x0EFF}, {0x1000, 0x109F}, {0x1780, 0x17FF}, {0x3040, 0x30FF},
    {0x3400, 0x4DBF}, {0x4E00, 0x9FFF}, {0xF900, 0xFAFF},
};

bool hasUnspacedScript(const QString& text) {
    for (const char32_t cp : text.toUcs4()) {
        for (const auto& range : kUnspacedScripts)
            if (cp >= range[0] && cp <= range[1])
                return true;
    }
    return false;
}

// One "*" per letter/digit; spaces and punctuation kept, combining marks
// dropped (they belong to the letter before them). Works on code points,
// not UTF-16 units, so a letter outside the BMP is still one "*".
QString maskLetters(const QString& text) {
    QString out;
    for (const char32_t cp : text.toUcs4()) {
        switch (QChar::category(cp)) {
        case QChar::Mark_NonSpacing:
        case QChar::Mark_SpacingCombining:
        case QChar::Mark_Enclosing:
            continue;
        default:
            break;
        }
        if (QChar::isLetterOrNumber(cp))
            out += QLatin1Char('*');
        else
            out += QString::fromUcs4(&cp, 1);
    }
    return out;
}

// Replaces every match of `re` in `text` with its masked form; returns how
// many it replaced via `count`.
QString maskMatches(const QString& text, const QRegularExpression& re, int captureGroup, int* count) {
    QString out;
    qsizetype last = 0;
    int n = 0;
    for (auto it = re.globalMatch(text); it.hasNext();) {
        const auto m = it.next();
        out += text.mid(last, m.capturedStart(0) - last);
        out += maskLetters(m.captured(captureGroup));
        last = m.capturedEnd(0);
        ++n;
    }
    out += text.mid(last);
    if (count)
        *count = n;
    return out;
}
}

QString maskExample(const QString& example, const QString& expression) {
    static const QRegularExpression marked(QStringLiteral("\\[\\[(.+?)\\]\\]"),
                                           QRegularExpression::UseUnicodePropertiesOption);
    int markedCount = 0;
    QString masked = maskMatches(example, marked, 1, &markedCount);
    masked.remove(QStringLiteral("[[")).remove(QStringLiteral("]]"));

    const QString expr = expression.trimmed();
    if (markedCount > 0 || expr.isEmpty())
        return masked;
    const QString escaped = QRegularExpression::escape(expr);
    const auto options = QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption;
    int found = 0;
    masked = maskMatches(masked, QRegularExpression(QStringLiteral("(?<!\\w)") + escaped + QStringLiteral("(?!\\w)"), options),
                         0, &found);
    // See main.py's mask_example: a substring match only for scripts written
    // without spaces, never where it would mask "cat" inside "category".
    if (found == 0 && hasUnspacedScript(expr))
        masked = maskMatches(masked, QRegularExpression(escaped, options), 0, nullptr);
    return masked;
}

QString buildPrompt(const QString& theme, int fromLanguageId, int toLanguageId, int wordCount) {
    const QString fromLang = LanguageHelper::displayName(static_cast<LanguageHelper::Language>(fromLanguageId));
    const QString toLang   = LanguageHelper::displayName(static_cast<LanguageHelper::Language>(toLanguageId));
    const int count = std::clamp(wordCount, 1, kMaxWordCount);
    const QString clippedTheme = theme.trimmed().left(kMaxThemeLength);

    return QStringLiteral(
        "Generate exactly %1 vocabulary flashcards for a language learner on the theme \"%2\".\n"
        "\"expression\" must be a single word or short phrase in %3.\n"
        "\"hint\" must be its translation or definition in %4.\n"
        "\"exampleUsage\" must be one short example sentence in %3 that uses the expression.\n"
        "In \"exampleUsage\", wrap the expression exactly as it appears in the sentence (including "
        "any inflected or conjugated form) in double square brackets, e.g. \"I use a [[spoon]] every day.\"\n"
        "Do not repeat words. Keep entries concise.\n"
        "All content must be suitable for learners of all ages: never include sexual or "
        "sexually suggestive content, nudity, profanity, slurs, insults, hate, harassment, "
        "graphic violence or drugs. If the theme asks for any of that, return an empty "
        "\"words\" array instead.")
        .arg(count).arg(clippedTheme, fromLang, toLang);
}

QJsonObject buildResponseSchema() {
    const QJsonObject schemaItem{
        {QStringLiteral("type"), QStringLiteral("OBJECT")},
        {QStringLiteral("properties"), QJsonObject{
            {QStringLiteral("expression"),   QJsonObject{{QStringLiteral("type"), QStringLiteral("STRING")}}},
            {QStringLiteral("hint"),         QJsonObject{{QStringLiteral("type"), QStringLiteral("STRING")}}},
            {QStringLiteral("exampleUsage"), QJsonObject{{QStringLiteral("type"), QStringLiteral("STRING")}}}
        }},
        {QStringLiteral("required"), QJsonArray{QStringLiteral("expression"), QStringLiteral("hint"), QStringLiteral("exampleUsage")}}
    };
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("OBJECT")},
        {QStringLiteral("properties"), QJsonObject{
            {QStringLiteral("words"), QJsonObject{
                {QStringLiteral("type"), QStringLiteral("ARRAY")},
                {QStringLiteral("items"), schemaItem}
            }}
        }},
        {QStringLiteral("required"), QJsonArray{QStringLiteral("words")}}
    };
}

QVariantList parseWords(const QJsonArray& words, int fromLanguageId, int toLanguageId) {
    QVariantList result;
    result.reserve(words.size());
    for (const auto& w : words) {
        const auto obj = w.toObject();
        QVariantMap rec;
        rec[QStringLiteral("languageFrom")] = fromLanguageId;
        rec[QStringLiteral("languageTo")]   = toLanguageId;
        rec[QStringLiteral("expression")]   = obj[QStringLiteral("expression")].toString();
        rec[QStringLiteral("hint")]         = obj[QStringLiteral("hint")].toString();
        rec[QStringLiteral("exampleUsage")] = maskExample(obj[QStringLiteral("exampleUsage")].toString(),
                                                          obj[QStringLiteral("expression")].toString());
        rec[QStringLiteral("audioPath")]    = QString();
        rec[QStringLiteral("imagePath")]    = QString();
        result.append(rec);
    }
    return result;
}

QVariantList parseWords(const QString& jsonText, int fromLanguageId, int toLanguageId) {
    const auto payload = QJsonDocument::fromJson(jsonText.toUtf8()).object();
    return parseWords(payload[QStringLiteral("words")].toArray(), fromLanguageId, toLanguageId);
}

}
