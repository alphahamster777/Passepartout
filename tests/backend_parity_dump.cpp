// Prints the C++ side of everything functions/main.py duplicates by hand, as
// JSON on stdout, for test_backend_parity.py to compare against the Python
// side. Input is one JSON object on stdin:
//   {"texts": [...], "wordPrompts": [{theme, from, to, count}, ...],
//    "rulePrompts": [{theme, gap, mc, combo, dragdrop, term, explanation, theory}, ...],
//    "masks": [{example, expression}, ...]}
// where from/to/term/explanation are LanguageHelper::Language ordinals.

#include "aiRuleSetShared.h"
#include "aiWordSetShared.h"
#include "contentFilter.h"
#include "languageHelper.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace {
QString langName(int id) {
    return LanguageHelper::displayName(static_cast<LanguageHelper::Language>(id));
}
}

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    QFile in;
    if (!in.open(stdin, QIODevice::ReadOnly))
        return 1;
    const QJsonObject input = QJsonDocument::fromJson(in.readAll()).object();

    QJsonArray tokens, restricted;
    for (const auto& v : input[QStringLiteral("texts")].toArray()) {
        tokens.append(QJsonArray::fromStringList(ContentFilter::normalizedTokens(v.toString())));
        restricted.append(ContentFilter::containsRestrictedTerm(v.toString()));
    }

    QJsonArray wordPrompts;
    for (const auto& v : input[QStringLiteral("wordPrompts")].toArray()) {
        const QJsonObject p = v.toObject();
        const int from = p[QStringLiteral("from")].toInt(), to = p[QStringLiteral("to")].toInt();
        wordPrompts.append(QJsonObject{
            {QStringLiteral("fromName"), langName(from)},
            {QStringLiteral("toName"), langName(to)},
            {QStringLiteral("prompt"), AiWordSetShared::buildPrompt(
                 p[QStringLiteral("theme")].toString(), from, to, p[QStringLiteral("count")].toInt())},
        });
    }

    QJsonArray rulePrompts;
    for (const auto& v : input[QStringLiteral("rulePrompts")].toArray()) {
        const QJsonObject p = v.toObject();
        const int term = p[QStringLiteral("term")].toInt();
        const int explanation = p[QStringLiteral("explanation")].toInt();
        const AiRuleSetShared::TypeCounts counts{
            p[QStringLiteral("gap")].toInt(), p[QStringLiteral("mc")].toInt(),
            p[QStringLiteral("combo")].toInt(), p[QStringLiteral("dragdrop")].toInt()};
        rulePrompts.append(QJsonObject{
            {QStringLiteral("termName"), langName(term)},
            {QStringLiteral("explanationName"), langName(explanation)},
            {QStringLiteral("prompt"), AiRuleSetShared::buildPrompt(
                 p[QStringLiteral("theme")].toString(), counts, term, explanation,
                 p[QStringLiteral("theory")].toBool(true))},
        });
    }

    QJsonArray masks;
    for (const auto& v : input[QStringLiteral("masks")].toArray()) {
        const QJsonObject m = v.toObject();
        masks.append(AiWordSetShared::maskExample(m[QStringLiteral("example")].toString(),
                                                  m[QStringLiteral("expression")].toString()));
    }

    const QJsonObject output{
        {QStringLiteral("constants"), QJsonObject{
            {QStringLiteral("wordModelName"), QLatin1String(AiWordSetShared::kModelName)},
            {QStringLiteral("ruleModelName"), QLatin1String(AiRuleSetShared::kModelName)},
            {QStringLiteral("wordMaxThemeLength"), AiWordSetShared::kMaxThemeLength},
            {QStringLiteral("ruleMaxThemeLength"), AiRuleSetShared::kMaxThemeLength},
            {QStringLiteral("maxWordCount"), AiWordSetShared::kMaxWordCount},
            {QStringLiteral("maxQuestionCount"), AiRuleSetShared::kMaxQuestionCount},
        }},
        {QStringLiteral("wordSchema"), AiWordSetShared::buildResponseSchema()},
        {QStringLiteral("ruleSchema"), AiRuleSetShared::buildResponseSchema()},
        {QStringLiteral("tokens"), tokens},
        {QStringLiteral("restricted"), restricted},
        {QStringLiteral("wordPrompts"), wordPrompts},
        {QStringLiteral("rulePrompts"), rulePrompts},
        {QStringLiteral("masks"), masks},
    };

    QFile out;
    if (!out.open(stdout, QIODevice::WriteOnly))
        return 1;
    out.write(QJsonDocument(output).toJson(QJsonDocument::Compact));
    return 0;
}
