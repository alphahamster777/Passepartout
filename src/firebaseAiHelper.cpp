#include "firebaseAiHelper.h"

#include "aiRuleSetShared.h"
#include "aiWordSetShared.h"
#include "firebaseConfig.h"
#include "languageHelper.h"

#include <QDateTime>
#include <QDebug>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSettings>
#include <QUrl>
#include <QUrlQuery>

namespace {
// Which Cloud Function (and therefore which monthly quota — see
// functions/main.py's FREE_MONTHLY_LIMIT / PRO_MONTHLY_LIMIT) this build
// talks to. Set by CMake's PASSEPARTOUT_TIER option; the Free build never
// contains the Pro URL at all, so there's no "I'm pro" flag to fake.
#if defined(PASSEPARTOUT_TIER_PRO)
constexpr auto kFunctionUrl = "https://europe-west1-passepartout-ca98f.cloudfunctions.net/generate_word_set_pro";
constexpr auto kRuleFunctionUrl = "https://europe-west1-passepartout-ca98f.cloudfunctions.net/generate_rule_set_pro";
#else
constexpr auto kFunctionUrl = "https://europe-west1-passepartout-ca98f.cloudfunctions.net/generate_word_set_free";
constexpr auto kRuleFunctionUrl = "https://europe-west1-passepartout-ca98f.cloudfunctions.net/generate_rule_set_free";
#endif

// Reporting isn't quota-bound, so both tiers share one function.
constexpr auto kReportFunctionUrl = "https://europe-west1-passepartout-ca98f.cloudfunctions.net/report_ai_content";
constexpr auto kDeleteAccountFunctionUrl = "https://europe-west1-passepartout-ca98f.cloudfunctions.net/delete_account";
// Above delete_account's timeout_sec in functions/main.py (120 s).
constexpr int kDeleteAccountTimeoutMs = 125000;
// Above RULE_FUNCTION_TIMEOUT_SEC in functions/main.py (120 s).
constexpr int kRuleRequestTimeoutMs = 125000;

constexpr auto kIdTokenSettingsKey = "Firebase/idToken";
constexpr auto kRefreshTokenSettingsKey = "Firebase/refreshToken";
constexpr auto kIdTokenExpirySettingsKey = "Firebase/idTokenExpiryEpochMs";
constexpr auto kMigratedToGoogleSignInKey = "Firebase/migratedToMandatoryGoogleSignIn";

// Refresh a bit before actual expiry so a request never starts with a token
// that expires mid-flight.
constexpr qint64 kExpiryMarginMs = 60'000;
}

FirebaseAiHelper::FirebaseAiHelper(QObject* parent)
    : QObject(parent)
    , m_nam(new QNetworkAccessManager(this))
{
    QSettings s;

    // One-time migration: isSignedIn() only checks "is some refresh token
    // cached" — it can't tell an old anonymous session (this app used to
    // sign in anonymously, invisibly, before Google sign-in became
    // mandatory) from a real Google one. Anything already stored here
    // predates that change and can only be a leftover anonymous account,
    // so discard it once rather than let it silently keep satisfying
    // isSignedIn() — otherwise an upgrading user never sees the sign-in
    // prompt at all and stays stuck on their old, unrelated (and possibly
    // already quota-exhausted) anonymous identity.
    if (!s.value(QLatin1String(kMigratedToGoogleSignInKey), false).toBool()) {
        s.remove(QLatin1String(kIdTokenSettingsKey));
        s.remove(QLatin1String(kRefreshTokenSettingsKey));
        s.remove(QLatin1String(kIdTokenExpirySettingsKey));
        s.setValue(QLatin1String(kMigratedToGoogleSignInKey), true);
    }

    m_idToken = s.value(QLatin1String(kIdTokenSettingsKey)).toString();
    m_refreshToken = s.value(QLatin1String(kRefreshTokenSettingsKey)).toString();
    m_idTokenExpiryEpochMs = s.value(QLatin1String(kIdTokenExpirySettingsKey), 0).toLongLong();
}

void FirebaseAiHelper::setGenerating(bool value) {
    if (m_generating == value)
        return;
    m_generating = value;
    emit generatingChanged();
}

void FirebaseAiHelper::applyQuota(const QJsonObject& payload) {
    bool changed = false;
    if (payload.contains(QStringLiteral("remaining"))) {
        m_remaining = payload[QStringLiteral("remaining")].toInt();
        changed = true;
    }
    if (payload.contains(QStringLiteral("limit"))) {
        m_monthlyLimit = payload[QStringLiteral("limit")].toInt();
        changed = true;
    }
    if (payload.contains(QStringLiteral("resetAt"))) {
        m_resetAt = payload[QStringLiteral("resetAt")].toString();
        changed = true;
    }
    if (changed)
        emit quotaChanged();
}

void FirebaseAiHelper::storeAuthResponse(const QJsonObject& obj, bool isRefreshResponse) {
    // The two Identity Toolkit endpoints name the same fields differently:
    // camelCase from accounts:signUp, snake_case from the token-refresh
    // endpoint. Both give expiresIn as a *string* number of seconds.
    const QString idToken = isRefreshResponse ? obj[QStringLiteral("id_token")].toString()
                                               : obj[QStringLiteral("idToken")].toString();
    const QString refreshToken = isRefreshResponse ? obj[QStringLiteral("refresh_token")].toString()
                                                    : obj[QStringLiteral("refreshToken")].toString();
    const QString expiresInStr = isRefreshResponse ? obj[QStringLiteral("expires_in")].toString()
                                                    : obj[QStringLiteral("expiresIn")].toString();
    const qint64 expiresInSecs = expiresInStr.toLongLong();

    const bool wasSignedIn = isSignedIn();
    m_idToken = idToken;
    m_refreshToken = refreshToken;
    m_idTokenExpiryEpochMs = QDateTime::currentMSecsSinceEpoch() + expiresInSecs * 1000;

    QSettings s;
    s.setValue(QLatin1String(kIdTokenSettingsKey), m_idToken);
    s.setValue(QLatin1String(kRefreshTokenSettingsKey), m_refreshToken);
    s.setValue(QLatin1String(kIdTokenExpirySettingsKey), m_idTokenExpiryEpochMs);
    if (wasSignedIn != isSignedIn())
        emit signedInChanged();
}

void FirebaseAiHelper::adoptSignIn(const QString& idToken, const QString& refreshToken, int expiresInSeconds) {
    // Same shape accounts:signUp's response takes in storeAuthResponse's
    // camelCase branch — reuse it rather than duplicating the QSettings writes.
    const QJsonObject asIfSignUpResponse{
        {QStringLiteral("idToken"), idToken},
        {QStringLiteral("refreshToken"), refreshToken},
        {QStringLiteral("expiresIn"), QString::number(expiresInSeconds)}
    };
    storeAuthResponse(asIfSignUpResponse, /*isRefreshResponse=*/false);
}

void FirebaseAiHelper::signOut() {
    const bool wasSignedIn = isSignedIn();
    m_idToken.clear();
    m_refreshToken.clear();
    m_idTokenExpiryEpochMs = 0;

    QSettings s;
    s.remove(QLatin1String(kIdTokenSettingsKey));
    s.remove(QLatin1String(kRefreshTokenSettingsKey));
    s.remove(QLatin1String(kIdTokenExpirySettingsKey));
    if (wasSignedIn)
        emit signedInChanged();
}

QString FirebaseAiHelper::userMessageFor(QNetworkReply* reply, int status, const QJsonObject& payload) const {
    // Shown to the user as-is, so always one of these translated strings —
    // never the server's own English "error" text or Qt's raw network error.
    // Codes are functions/main.py's (see the comment above its
    // CONTENT_REFUSED_MESSAGE); status is the fallback for a server that
    // predates them.
    const QString code = payload[QStringLiteral("code")].toString();
    if (code == QLatin1String("content_refused") || status == 422)
        return tr("This topic can't be generated. The AI only creates content suitable for all ages — "
                  "sexual, profane or offensive topics aren't supported. Please try a different topic.");
    if (code == QLatin1String("limit_reached"))
        return tr("You've used all your AI generations for this month. Try again next month.");
    if (code == QLatin1String("report_limit_reached"))
        return tr("Too many reports today — please try again tomorrow.");
    if (code == QLatin1String("ai_busy") || status == 503)
        return tr("The AI service is busy right now — please try again in a moment.");
    if (code == QLatin1String("theme_required"))
        return tr("Enter a theme first.");
    if (code == QLatin1String("theme_too_long"))
        return tr("The theme is too long (max %1 characters).").arg(AiWordSetShared::kMaxThemeLength);
    if (code == QLatin1String("no_question_types"))
        return tr("Set at least one question type above zero.");
    if (code == QLatin1String("unauthorized") || status == 401)
        return tr("Your session expired — please sign in again.");
    if (status == 429)
        return tr("You've used all your AI generations for this month. Try again next month.");
    if (reply && reply->error() == QNetworkReply::TimeoutError)
        return tr("The AI took too long to answer. Please try again.");
    // No HTTP status at all means the request never reached the server.
    if (status == 0 && reply && reply->error() != QNetworkReply::NoError
            && reply->error() != QNetworkReply::OperationCanceledError)
        return tr("Couldn't reach the server. Check your internet connection and try again.");
    return tr("Something went wrong. Please try again.");
}

QJsonObject FirebaseAiHelper::idTokenClaims() const {
    const QList<QByteArray> parts = m_idToken.toLatin1().split('.');
    if (parts.size() < 2)
        return {};
    const QByteArray json = QByteArray::fromBase64(parts.at(1),
        QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    return QJsonDocument::fromJson(json).object();
}

QString FirebaseAiHelper::uid() const {
    const QJsonObject claims = idTokenClaims();
    const QString userId = claims[QStringLiteral("user_id")].toString();
    return userId.isEmpty() ? claims[QStringLiteral("sub")].toString() : userId;
}

QString FirebaseAiHelper::email() const {
    return idTokenClaims()[QStringLiteral("email")].toString();
}

void FirebaseAiHelper::ensureSignedIn(std::function<void(bool, const QString&)> onReady) {
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (!m_idToken.isEmpty() && now < m_idTokenExpiryEpochMs - kExpiryMarginMs) {
        onReady(true, m_idToken);
        return;
    }
    if (!m_refreshToken.isEmpty()) {
        refreshIdToken(std::move(onReady));
        return;
    }
    onReady(false, tr("Not signed in."));
}

void FirebaseAiHelper::refreshIdToken(std::function<void(bool, const QString&)> onReady) {
    QUrl url(QStringLiteral("https://securetoken.googleapis.com/v1/token"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("key"), QLatin1String(FirebaseConfig::kWebApiKey));
    url.setQuery(query);

    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/x-www-form-urlencoded"));
    req.setTransferTimeout(15000);

    QUrlQuery form;
    form.addQueryItem(QStringLiteral("grant_type"), QStringLiteral("refresh_token"));
    form.addQueryItem(QStringLiteral("refresh_token"), m_refreshToken);

    auto* reply = m_nam->post(req, form.toString(QUrl::FullyEncoded).toUtf8());
    connect(reply, &QNetworkReply::finished, this, [this, reply, onReady = std::move(onReady)]() mutable {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            // The stored refresh token itself may have been revoked/expired —
            // there's no anonymous fallback anymore, so this just means the
            // user needs to sign in again.
            signOut();
            onReady(false, tr("Your session expired — please sign in again."));
            return;
        }
        const auto obj = QJsonDocument::fromJson(reply->readAll()).object();
        storeAuthResponse(obj, /*isRefreshResponse=*/true);
        if (m_idToken.isEmpty()) {
            onReady(false, tr("Something went wrong. Please try again."));
            return;
        }
        onReady(true, m_idToken);
    });
}

void FirebaseAiHelper::refreshQuota() {
    ensureSignedIn([this](bool ok, const QString& idTokenOrError) {
        if (!ok)
            return; // silent — this is a background convenience, not a user action
        QNetworkRequest req{QUrl(QLatin1String(kFunctionUrl))};
        req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        req.setRawHeader("Authorization", "Bearer " + idTokenOrError.toUtf8());
        req.setTransferTimeout(15000);

        const QJsonObject body{{QStringLiteral("checkOnly"), true}};
        auto* reply = m_nam->post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
        connect(reply, &QNetworkReply::finished, this, [this, reply]() {
            reply->deleteLater();
            if (reply->error() != QNetworkReply::NoError)
                return;
            applyQuota(QJsonDocument::fromJson(reply->readAll()).object());
        });
    });
}

void FirebaseAiHelper::generateWordSet(const QString& theme, int fromLanguageId,
                                        int toLanguageId, int wordCount) {
    if (theme.trimmed().isEmpty()) {
        emit generationFailed(tr("Enter a theme first."));
        return;
    }

    setGenerating(true);
    m_cancelled = false;
    ensureSignedIn([this, theme, fromLanguageId, toLanguageId, wordCount]
                   (bool ok, const QString& idTokenOrError) {
        if (m_cancelled)
            return;
        if (!ok) {
            setGenerating(false);
            emit generationFailed(idTokenOrError);
            return;
        }
        postGenerate(idTokenOrError, theme, fromLanguageId, toLanguageId, wordCount);
    });
}

void FirebaseAiHelper::postGenerate(const QString& idToken, const QString& theme,
                                     int fromLanguageId, int toLanguageId, int wordCount) {
    const QString fromLang = LanguageHelper::displayName(static_cast<LanguageHelper::Language>(fromLanguageId));
    const QString toLang   = LanguageHelper::displayName(static_cast<LanguageHelper::Language>(toLanguageId));

    const QJsonObject body{
        {QStringLiteral("theme"), theme.trimmed()},
        {QStringLiteral("fromLanguage"), fromLang},
        {QStringLiteral("toLanguage"), toLang},
        {QStringLiteral("wordCount"), wordCount}
    };

    QNetworkRequest req{QUrl(QLatin1String(kFunctionUrl))};
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setRawHeader("Authorization", "Bearer " + idToken.toUtf8());
    req.setTransferTimeout(30000); // the function itself calls Gemini, so allow more slack

    auto* reply = m_nam->post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
    m_currentReply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, fromLanguageId, toLanguageId]() {
        reply->deleteLater();
        setGenerating(false);
        if (m_currentReply == reply)
            m_currentReply = nullptr;

        const bool wasCancelled = m_cancelled;
        m_cancelled = false;
        if (wasCancelled)
            return;

        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray raw = reply->readAll();
        const auto payload = QJsonDocument::fromJson(raw).object();
        applyQuota(payload); // present on both success and the 429/limit-reached error

        if (reply->error() != QNetworkReply::NoError || status != 200) {
            if (!payload.isEmpty())
                qWarning() << "Word-set generation failed:" << status << payload[QStringLiteral("error")].toString();
            emit generationFailed(userMessageFor(reply, status, payload));
            return;
        }

        const QVariantList result = AiWordSetShared::parseWords(
            payload[QStringLiteral("words")].toArray(), fromLanguageId, toLanguageId);
        if (result.isEmpty()) {
            emit generationFailed(tr("Something went wrong. Please try again."));
            return;
        }
        emit wordSetGenerated(result);
    });
}

void FirebaseAiHelper::cancelGeneration() {
    m_cancelled = true;
    if (m_currentReply)
        m_currentReply->abort();
    setGenerating(false);
}

void FirebaseAiHelper::setRuleGenerating(bool value) {
    if (m_ruleGenerating == value)
        return;
    m_ruleGenerating = value;
    emit ruleGeneratingChanged();
}

void FirebaseAiHelper::applyRuleQuota(const QJsonObject& payload) {
    bool changed = false;
    if (payload.contains(QStringLiteral("remaining"))) {
        m_ruleRemaining = payload[QStringLiteral("remaining")].toInt();
        changed = true;
    }
    if (payload.contains(QStringLiteral("limit"))) {
        m_ruleMonthlyLimit = payload[QStringLiteral("limit")].toInt();
        changed = true;
    }
    if (payload.contains(QStringLiteral("resetAt"))) {
        m_ruleResetAt = payload[QStringLiteral("resetAt")].toString();
        changed = true;
    }
    if (changed)
        emit ruleQuotaChanged();
}

void FirebaseAiHelper::refreshRuleQuota() {
    ensureSignedIn([this](bool ok, const QString& idTokenOrError) {
        if (!ok)
            return; // silent — this is a background convenience, not a user action
        QNetworkRequest req{QUrl(QLatin1String(kRuleFunctionUrl))};
        req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        req.setRawHeader("Authorization", "Bearer " + idTokenOrError.toUtf8());
        req.setTransferTimeout(15000);

        const QJsonObject body{{QStringLiteral("checkOnly"), true}};
        auto* reply = m_nam->post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
        connect(reply, &QNetworkReply::finished, this, [this, reply]() {
            reply->deleteLater();
            if (reply->error() != QNetworkReply::NoError)
                return;
            applyRuleQuota(QJsonDocument::fromJson(reply->readAll()).object());
        });
    });
}

void FirebaseAiHelper::generateRuleSet(const QString& theme, int gapCount, int mcCount,
                                        int comboCount, int dragdropCount,
                                        int termLanguageId, int explanationLanguageId,
                                        bool includeTheory) {
    if (theme.trimmed().isEmpty()) {
        emit ruleGenerationFailed(tr("Enter a theme first."));
        return;
    }
    if (gapCount <= 0 && mcCount <= 0 && comboCount <= 0 && dragdropCount <= 0) {
        emit ruleGenerationFailed(tr("Set at least one question type above zero."));
        return;
    }

    setRuleGenerating(true);
    m_ruleCancelled = false;
    ensureSignedIn([this, theme, gapCount, mcCount, comboCount, dragdropCount,
                    termLanguageId, explanationLanguageId, includeTheory]
                   (bool ok, const QString& idTokenOrError) {
        if (m_ruleCancelled)
            return;
        if (!ok) {
            setRuleGenerating(false);
            emit ruleGenerationFailed(idTokenOrError);
            return;
        }
        postGenerateRule(idTokenOrError, theme, gapCount, mcCount, comboCount, dragdropCount,
                          termLanguageId, explanationLanguageId, includeTheory);
    });
}

void FirebaseAiHelper::postGenerateRule(const QString& idToken, const QString& theme, int gapCount,
                                         int mcCount, int comboCount, int dragdropCount,
                                         int termLanguageId, int explanationLanguageId,
                                         bool includeTheory) {
    const QString termLang = LanguageHelper::displayName(static_cast<LanguageHelper::Language>(termLanguageId));
    const QString explanationLang =
        LanguageHelper::displayName(static_cast<LanguageHelper::Language>(explanationLanguageId));

    const QJsonObject body{
        {QStringLiteral("theme"), theme.trimmed()},
        {QStringLiteral("gapCount"), gapCount},
        {QStringLiteral("mcCount"), mcCount},
        {QStringLiteral("comboCount"), comboCount},
        {QStringLiteral("dragdropCount"), dragdropCount},
        {QStringLiteral("termLanguage"), termLang},
        {QStringLiteral("explanationLanguage"), explanationLang},
        {QStringLiteral("includeTheory"), includeTheory},
        // Without it the function sends the plain-paragraph theory older
        // app versions read (see _handle_generate_rules in functions/main.py).
        {QStringLiteral("theoryFormat"), QStringLiteral("blocks")}
    };

    QNetworkRequest req{QUrl(QLatin1String(kRuleFunctionUrl))};
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setRawHeader("Authorization", "Bearer " + idToken.toUtf8());
    // A structured explanation with tables can take Gemini over a minute —
    // above the function's own time budget (RULE_GEMINI_BUDGET_SEC in
    // functions/main.py), so the function always answers first.
    req.setTransferTimeout(kRuleRequestTimeoutMs);

    auto* reply = m_nam->post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
    m_currentRuleReply = reply;
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, gapCount, mcCount, comboCount, dragdropCount]() {
        reply->deleteLater();
        setRuleGenerating(false);
        if (m_currentRuleReply == reply)
            m_currentRuleReply = nullptr;

        const bool wasCancelled = m_ruleCancelled;
        m_ruleCancelled = false;
        if (wasCancelled)
            return;

        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray raw = reply->readAll();
        const auto payload = QJsonDocument::fromJson(raw).object();
        applyRuleQuota(payload); // present on both success and the 429/limit-reached error

        if (reply->error() != QNetworkReply::NoError || status != 200) {
            if (!payload.isEmpty())
                qWarning() << "Rule-set generation failed:" << status << payload[QStringLiteral("error")].toString();
            emit ruleGenerationFailed(userMessageFor(reply, status, payload));
            return;
        }

        const AiRuleSetShared::TypeCounts counts{gapCount, mcCount, comboCount, dragdropCount};
        const QVariantMap result = AiRuleSetShared::parseRuleSet(payload, counts);
        if (result.value(QStringLiteral("questions")).toList().isEmpty()) {
            emit ruleGenerationFailed(tr("Something went wrong. Please try again."));
            return;
        }
        emit ruleSetGenerated(result);
    });
}

void FirebaseAiHelper::cancelRuleGeneration() {
    m_ruleCancelled = true;
    if (m_currentRuleReply)
        m_currentRuleReply->abort();
    setRuleGenerating(false);
}

void FirebaseAiHelper::reportContent(const QString& kind, const QString& theme, const QString& content,
                                      const QString& reason, const QString& comment) {
    if (m_reporting)
        return;
    m_reporting = true;
    emit reportingChanged();

    ensureSignedIn([this, kind, theme, content, reason, comment](bool ok, const QString& idTokenOrError) {
        if (!ok) {
            m_reporting = false;
            emit reportingChanged();
            emit reportFailed(idTokenOrError);
            return;
        }
        const QJsonObject body{
            {QStringLiteral("kind"), kind},
            {QStringLiteral("theme"), theme},
            {QStringLiteral("content"), content},
            {QStringLiteral("reason"), reason},
            {QStringLiteral("comment"), comment.trimmed()}
        };
        QNetworkRequest req{QUrl(QLatin1String(kReportFunctionUrl))};
        req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        req.setRawHeader("Authorization", "Bearer " + idTokenOrError.toUtf8());
        req.setTransferTimeout(15000);

        auto* reply = m_nam->post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
        connect(reply, &QNetworkReply::finished, this, [this, reply]() {
            reply->deleteLater();
            m_reporting = false;
            emit reportingChanged();

            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (reply->error() != QNetworkReply::NoError || status != 200) {
                const auto payload = QJsonDocument::fromJson(reply->readAll()).object();
                if (!payload.isEmpty())
                    qWarning() << "AI content report failed:" << status << payload[QStringLiteral("error")].toString();
                emit reportFailed(userMessageFor(reply, status, payload));
                return;
            }
            emit reportSent();
        });
    });
}

void FirebaseAiHelper::deleteAccount() {
    if (m_deletingAccount)
        return;
    m_deletingAccount = true;
    emit deletingAccountChanged();

    ensureSignedIn([this](bool ok, const QString& idTokenOrError) {
        if (!ok) {
            m_deletingAccount = false;
            emit deletingAccountChanged();
            emit accountDeletionFailed(idTokenOrError);
            return;
        }
        QNetworkRequest req{QUrl(QLatin1String(kDeleteAccountFunctionUrl))};
        req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        req.setRawHeader("Authorization", "Bearer " + idTokenOrError.toUtf8());
        req.setTransferTimeout(kDeleteAccountTimeoutMs);

        auto* reply = m_nam->post(req, QByteArrayLiteral("{}"));
        connect(reply, &QNetworkReply::finished, this, [this, reply]() {
            reply->deleteLater();
            m_deletingAccount = false;
            emit deletingAccountChanged();

            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (reply->error() != QNetworkReply::NoError || status != 200) {
                const auto payload = QJsonDocument::fromJson(reply->readAll()).object();
                if (!payload.isEmpty())
                    qWarning() << "Account deletion failed:" << status << payload[QStringLiteral("error")].toString();
                // userMessageFor's timeout text is about the AI.
                emit accountDeletionFailed(reply->error() == QNetworkReply::TimeoutError
                                               ? tr("Something went wrong. Please try again.")
                                               : userMessageFor(reply, status, payload));
                return;
            }
            // The server no longer knows this account; nothing to keep.
            signOut();
            emit accountDeleted();
        });
    });
}
