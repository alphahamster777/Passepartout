#pragma once

#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QObject>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqml.h>

#include <functional>

// Talks to a Firebase Cloud Function that: verifies a Firebase Auth ID
// token, checks/increments a per-user monthly counter in Firestore, and only
// then calls Gemini and returns the words. The Gemini key lives only in the
// function's environment — never on this device — and usage is capped per
// user, unlike GeminiHelper's direct-call path (kept around for offline/
// no-deployment-needed local testing).
//
// Sign-in is mandatory and handled entirely by GoogleSignInHelper (Apple
// later) — this class no longer creates anonymous accounts itself. It just
// persists whatever session GoogleSignInHelper hands it (adoptSignIn()) and
// refreshes that session's token as needed; if there's no session yet,
// generateWordSet()/refreshQuota() fail with "not signed in" instead of
// silently signing someone in.
//
// Which of two quotas applies (functions/main.py's FREE_MONTHLY_LIMIT vs
// PRO_MONTHLY_LIMIT) is decided entirely by which Cloud Function URL this
// build was compiled with — see PASSEPARTOUT_TIER in CMakeLists.txt and the
// kFunctionUrl #if in the .cpp. There's no runtime "am I pro" flag.
//
// Everything here is plain HTTPS via QNetworkAccessManager (Firebase
// Authentication's REST API for anonymous sign-in, then a normal POST to the
// function), so — unlike an approach built on Firebase's native client SDKs
// — this works identically on every Qt platform without any per-platform
// native bridge.
//
// The Web API Key and Cloud Function URL are hardcoded in the .cpp — neither
// is a secret (Firebase's own docs say the Web API Key is safe to embed;
// the function URL is a public HTTPS endpoint that does nothing without a
// valid ID token), so there's no reason to make the user paste them in.
class FirebaseAiHelper : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(bool generating READ isGenerating NOTIFY generatingChanged)
    // Remaining generations the signed-in user has left this month, the
    // monthly cap, and when it resets (ISO 8601 UTC) — -1 for
    // remaining/monthlyLimit until the first quota check/generation of this
    // session comes back, since Firestore is the source of truth and
    // there's nothing useful to guess before asking it.
    Q_PROPERTY(int remaining READ remaining NOTIFY quotaChanged)
    Q_PROPERTY(int monthlyLimit READ monthlyLimit NOTIFY quotaChanged)
    Q_PROPERTY(QString resetAt READ resetAt NOTIFY quotaChanged)
    // True once a session from GoogleSignInHelper has been adopted. QML uses
    // this to decide whether to show the AI dialog or a sign-in prompt.
    Q_PROPERTY(bool signedIn READ isSignedIn NOTIFY signedInChanged)

    // Rule-set generation's own parallel state — a separate Cloud
    // Function (generate_rule_set_free/pro) and its own Firestore usage
    // bucket, so generating a rule set doesn't consume/share the word-set
    // quota above, or vice versa. See generateRuleSet()'s .cpp comment.
    Q_PROPERTY(bool ruleGenerating READ isRuleGenerating NOTIFY ruleGeneratingChanged)
    Q_PROPERTY(int ruleRemaining READ ruleRemaining NOTIFY ruleQuotaChanged)
    Q_PROPERTY(int ruleMonthlyLimit READ ruleMonthlyLimit NOTIFY ruleQuotaChanged)
    Q_PROPERTY(QString ruleResetAt READ ruleResetAt NOTIFY ruleQuotaChanged)

    // True while a reportContent() request is in flight.
    Q_PROPERTY(bool reporting READ isReporting NOTIFY reportingChanged)

    // The signed-in Google account's email address, "" when signed out.
    Q_PROPERTY(QString email READ email NOTIFY signedInChanged)
    // True while a deleteAccount() request is in flight.
    Q_PROPERTY(bool deletingAccount READ isDeletingAccount NOTIFY deletingAccountChanged)

public:
    explicit FirebaseAiHelper(QObject* parent = nullptr);

    bool isGenerating() const { return m_generating; }
    int remaining() const { return m_remaining; }
    int monthlyLimit() const { return m_monthlyLimit; }
    QString resetAt() const { return m_resetAt; }
    bool isSignedIn() const { return !m_refreshToken.isEmpty(); }

    bool isRuleGenerating() const { return m_ruleGenerating; }
    int ruleRemaining() const { return m_ruleRemaining; }
    int ruleMonthlyLimit() const { return m_ruleMonthlyLimit; }
    QString ruleResetAt() const { return m_ruleResetAt; }
    bool isReporting() const { return m_reporting; }
    QString email() const;
    bool isDeletingAccount() const { return m_deletingAccount; }

    Q_INVOKABLE void generateWordSet(const QString& theme, int fromLanguageId,
                                      int toLanguageId, int wordCount);
    Q_INVOKABLE void cancelGeneration();

    // Fetches remaining/monthlyLimit/resetAt without generating anything —
    // call when the AI dialog opens so the counter is populated before the
    // first Generate tap of the session. Fails silently (no generationFailed
    // emission) since it's a background convenience, not a user action.
    Q_INVOKABLE void refreshQuota();

    // Rule-set counterparts of the three above.
    // The four counts are dialed in independently (one +/- control per
    // question type in CreatingRuleSet.qml) rather than one combined total —
    // see AiRuleSetShared::TypeCounts. Plain ints (not that struct) here so
    // this stays a normal QML-invokable signature with no extra metatype
    // registration. termLanguageId/explanationLanguageId are LanguageHelper::
    // Language enum values — termLanguageId governs the generated question
    // sentences/options/answers (the language being learned), same role as
    // generateWordSet's fromLanguageId; explanationLanguageId governs the
    // "theory" paragraphs, same role as toLanguageId — so a learner can be
    // quizzed in the target language while still reading the rule
    // explanation in one they understand. includeTheory is CreatingRuleSet.
    // qml's "Explain grammar" toggle (on by default) — false skips asking
    // Gemini for "theory" altogether, so ruleSetGenerated's theory comes
    // back empty instead of a generated explanation.
    Q_INVOKABLE void generateRuleSet(const QString& theme, int gapCount, int mcCount,
                                      int comboCount, int dragdropCount,
                                      int termLanguageId, int explanationLanguageId,
                                      bool includeTheory = true);
    Q_INVOKABLE void cancelRuleGeneration();
    Q_INVOKABLE void refreshRuleQuota();

    // Flags AI-generated content as inappropriate/wrong — Google Play's
    // AI-Generated Content policy requires an in-app way to do this. Sends
    // it to the report_ai_content Cloud Function (functions/main.py's
    // _handle_report), which stores it in Firestore for review. `kind` is
    // "wordSet" or "ruleSet"; `content` is the generated JSON as a string;
    // `reason` is one of that function's REPORT_REASONS ("sexual",
    // "hateful", "violent", "profanity", "inaccurate", "other"). Emits
    // reportSent or reportFailed.
    Q_INVOKABLE void reportContent(const QString& kind, const QString& theme, const QString& content,
                                    const QString& reason, const QString& comment);

    // Persists a session obtained elsewhere (GoogleSignInHelper's OAuth
    // flow) — wired via a QML Connections block to that class's
    // signInSucceeded signal, keeping the two singletons decoupled in C++.
    Q_INVOKABLE void adoptSignIn(const QString& idToken, const QString& refreshToken,
                                  int expiresInSeconds);

    // Clears the local session. Does not revoke it server-side (Identity
    // Toolkit has no simple REST "log out" — the refresh token just stops
    // being used); good enough for "switch accounts" on this device.
    Q_INVOKABLE void signOut();

    // Deletes the account and everything stored for it on the server (the
    // delete_account Cloud Function, functions/account.py), then signs out.
    // Sets on this device are kept. Emits accountDeleted or
    // accountDeletionFailed.
    Q_INVOKABLE void deleteAccount();

    // Reuses a still-valid ID token, or refreshes an expired one — calls
    // `onReady` with (true, idToken), or (false, "not signed in"/an error)
    // if there's no session at all or the refresh fails. Public so other
    // Cloud Function clients (CloudBackup) share this one session.
    void ensureSignedIn(std::function<void(bool ok, const QString& idTokenOrError)> onReady);

    // The signed-in account's Firebase uid, read from the cached ID token's
    // claims ("" when signed out). Only used to tell accounts apart on this
    // device — the server takes the uid from the verified token, never
    // from the client.
    QString uid() const;

    // Must be named "create" — that's the only name Qt's QML_SINGLETON
    // machinery recognizes as a custom factory; anything else is silently
    // ignored in favor of default-constructing the singleton instead.
    static QObject* create(QQmlEngine*, QJSEngine*) { return new FirebaseAiHelper(); }

signals:
    void generatingChanged();
    void quotaChanged();
    void signedInChanged();
    void wordSetGenerated(const QVariantList& words);
    void generationFailed(const QString& error);

    void ruleGeneratingChanged();
    void ruleQuotaChanged();
    // {theory:{blocks:[...]}, questions:[...]} — see AiRuleSetShared::parseRuleSet.
    void ruleSetGenerated(const QVariantMap& ruleSet);
    void ruleGenerationFailed(const QString& error);

    void reportingChanged();
    void reportSent();
    void reportFailed(const QString& error);

    void deletingAccountChanged();
    void accountDeleted();
    void accountDeletionFailed(const QString& error);

private:
    void setGenerating(bool value);
    void setRuleGenerating(bool value);

    void refreshIdToken(std::function<void(bool ok, const QString& idTokenOrError)> onReady);
    void storeAuthResponse(const QJsonObject& obj, bool isRefreshResponse);
    void applyQuota(const QJsonObject& payload);
    // The cached ID token's payload (its claims); empty when signed out.
    QJsonObject idTokenClaims() const;
    // The translated, user-facing message for a failed Cloud Function call
    // — maps the server's "code" (or failing that, the HTTP status) to one
    // of a small set of tr() strings. See the .cpp for the mapping.
    QString userMessageFor(QNetworkReply* reply, int status, const QJsonObject& payload) const;

    void postGenerate(const QString& idToken, const QString& theme,
                       int fromLanguageId, int toLanguageId, int wordCount);
    void applyRuleQuota(const QJsonObject& payload);
    void postGenerateRule(const QString& idToken, const QString& theme, int gapCount, int mcCount,
                           int comboCount, int dragdropCount,
                           int termLanguageId, int explanationLanguageId, bool includeTheory);

    QNetworkAccessManager* m_nam;

    QString m_idToken;
    QString m_refreshToken;
    qint64 m_idTokenExpiryEpochMs = 0;

    QNetworkReply* m_currentReply = nullptr;
    bool m_cancelled = false;
    bool m_generating = false;

    int m_remaining = -1;
    int m_monthlyLimit = -1;
    QString m_resetAt;

    // Kept fully separate from the word-set reply/state above so an
    // in-flight rule-set generation can't be cancelled/overwritten by a
    // word-set one (or vice versa) if both pages somehow ended up open at
    // once, and so each dialog's quota line reflects its own feature.
    QNetworkReply* m_currentRuleReply = nullptr;
    bool m_ruleCancelled = false;
    bool m_ruleGenerating = false;

    bool m_reporting = false;
    bool m_deletingAccount = false;

    int m_ruleRemaining = -1;
    int m_ruleMonthlyLimit = -1;
    QString m_ruleResetAt;
};
