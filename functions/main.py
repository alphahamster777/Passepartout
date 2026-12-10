"""Cloud Functions backing Passepartout's AI word-set and rule-set generators.

Five deployed functions — one pair per feature, plus content reporting:
- generate_word_set_free / generate_word_set_pro share _handle_generate().
- generate_rule_set_free / generate_rule_set_pro share _handle_generate_rules().
- report_ai_content (_handle_report) — in-app flagging of generated content,
  required by Google Play's AI-Generated Content policy. See the "Content
  safety" section below for how generation itself is kept policy-compliant.
- set_backup (backup.handle_backup) — cloud backup/restore of the user's
  sets, capped at backup.BACKUP_LIMIT_BYTES per user. See backup.py.
Each pair differs only in monthly quota. There's no client-supplied "I'm pro"
flag to fake: which limit applies is decided by which URL the calling app
was built with (see FirebaseAiHelper's PASSEPARTOUT_TIER build option), and
the Free build never contains the Pro URLs at all. The residual risk is
someone who legitimately bought the Pro app leaking a URL publicly — much
narrower than an anyone-can-spoof flag, and reasonable to accept for now.
PRO_EMAILS below grants specific accounts the Pro limit regardless of which
URL they call.

Word-set calls take a Firebase Auth ID token and {theme, fromLanguage,
toLanguage, wordCount}; rule-set calls take {theme, gapCount, mcCount,
comboCount, dragdropCount} — one independent count per question type. Both
verify the token, enforce a per-user monthly quota in Firestore (in separate
buckets — see _handle_generate_rules' comment), call Gemini, and return the
generated content plus the caller's remaining quota. The Gemini API key
lives only here (as a Secret Manager secret) — it never reaches the client.

Keep build_prompt()/build_schema() in sync with AiWordSetShared, and
build_rule_prompt()/build_rule_schema() with AiRuleSetShared
(include/aiWordSetShared.h+.cpp / include/aiRuleSetShared.h+.cpp) on the C++
side — there's no code sharing across the language boundary, so this is a
manual port of the same wording/shape.
"""

import json
import os
import re
import time
import unicodedata
from datetime import datetime, timezone

import requests
from firebase_admin import auth, firestore, initialize_app
from firebase_functions import https_fn, options

import backup

initialize_app()

# requests' HTTPError (and the bare exception text from a failed call in
# general) stringifies to the full request URL, which includes the Gemini
# API key as a "?key=..." query param — this strips it before anything ever
# reaches print()/Cloud Logging. The client never saw the raw exception to
# begin with (see the module docstring), but Cloud Logging is readable by
# anyone with log-viewer access on the project, which is a wider audience
# than "safe to leak a key to" — so the raw exception must never be logged
# either.
_API_KEY_QUERY_RE = re.compile(r"([?&]key=)[^&\s]+")


def _redact(text: str) -> str:
    return _API_KEY_QUERY_RE.sub(r"\1REDACTED", str(text))


# ── Content safety (Google Play Sexual Content / AI-Generated Content) ──────
#
# Play requires AI generators to prevent the generation of restricted
# content, so there are four layers here, cheapest first:
# 1. _contains_restricted(theme) refuses an obviously restricted theme before
#    any quota is charged or Gemini is called.
# 2. CONTENT_RULES tells Gemini itself what's off-limits (and to return
#    nothing instead) — also in the C++ prompts (aiWordSetShared.cpp /
#    aiRuleSetShared.cpp), keep the wording in sync.
# 3. SAFETY_SETTINGS has Gemini's own classifiers block at the strictest
#    threshold; a blocked response raises ContentBlockedError.
# 4. Every generated item is re-checked with _contains_restricted and dropped
#    if it matches, in case anything slipped past 1-3.
# Users can additionally flag anything that still gets through, in-app, via
# report_ai_content below (also a Play requirement for AI generators).

CONTENT_RULES = (
    "All content must be suitable for learners of all ages: never include sexual or "
    "sexually suggestive content, nudity, profanity, slurs, insults, hate, harassment, "
    "graphic violence or drugs."
)

# Every error response carries a stable "code" (content_refused,
# limit_reached, ai_busy, ai_failed, theme_required, theme_too_long,
# no_question_types, report_limit_reached, unauthorized, bad_request) next to
# its English "error" text. The app shows its own translated message per
# code (FirebaseAiHelper::userMessageFor) — "error" is only for logs/curl,
# so rewording it never needs an app update, but adding or renaming a code
# does.
CONTENT_REFUSED_MESSAGE = (
    "This theme can't be generated. Passepartout's AI only creates content suitable for all "
    "ages — sexual, profane or offensive topics aren't supported. Try a different theme."
)

SAFETY_SETTINGS = [
    {"category": category, "threshold": "BLOCK_LOW_AND_ABOVE"}
    for category in (
        "HARM_CATEGORY_SEXUALLY_EXPLICIT",
        "HARM_CATEGORY_HARASSMENT",
        "HARM_CATEGORY_HATE_SPEECH",
        "HARM_CATEGORY_DANGEROUS_CONTENT",
    )
]

_BLOCKED_FINISH_REASONS = {"SAFETY", "PROHIBITED_CONTENT", "BLOCKLIST", "SPII"}


class ContentBlockedError(Exception):
    """Gemini's own safety filters refused the prompt or the response."""


# Same file CMake embeds into the app for ContentFilter (contentFilter.cpp) —
# the one shared list. Only the "Strict" scope (words/phrases/stems) is used
# here; "image_only_words" are too ambiguous to refuse text over.
_LEET = str.maketrans({"0": "o", "1": "i", "3": "e", "4": "a", "@": "a", "5": "s", "$": "s"})


def _normalize_tokens(text: str) -> list[str]:
    """Mirrors ContentFilter's normalizedTokens() in contentFilter.cpp — keep
    both identical, or the shared term list will match differently on each
    side: NFKD, drop combining marks, casefold (which also turns ß into ss),
    map a few leetspeak characters, then split on anything that isn't a
    letter/digit."""
    decomposed = unicodedata.normalize("NFKD", str(text))
    folded = "".join(c for c in decomposed if unicodedata.category(c) != "Mn").casefold()
    folded = folded.translate(_LEET)
    tokens, current = [], []
    for c in folded:
        if c.isalnum():
            current.append(c)
        elif current:
            tokens.append("".join(current))
            current = []
    if current:
        tokens.append("".join(current))
    return tokens


def _load_restricted_terms():
    with open(os.path.join(os.path.dirname(__file__), "restricted_terms.json"), encoding="utf-8") as f:
        raw = json.load(f)
    words = {t for w in raw["words"] for t in _normalize_tokens(w)}
    phrases = [f" {' '.join(toks)} " for p in raw["phrases"] if (toks := _normalize_tokens(p))]
    stems = [s for s in ("".join(_normalize_tokens(s)) for s in raw["stems"]) if s]
    return words, phrases, stems


_RESTRICTED_WORDS, _RESTRICTED_PHRASES, _RESTRICTED_STEMS = _load_restricted_terms()


def _contains_restricted(text: str) -> bool:
    tokens = _normalize_tokens(text)
    if not tokens:
        return False
    if any(t in _RESTRICTED_WORDS for t in tokens):
        return True
    joined = f" {' '.join(tokens)} "
    return (any(p in joined for p in _RESTRICTED_PHRASES)
            or any(s in joined for s in _RESTRICTED_STEMS))


def _item_is_restricted(item) -> bool:
    """True if any string anywhere inside a generated item (a word dict, a
    question dict with its options/answers lists, a theory paragraph) is
    restricted."""
    if isinstance(item, dict):
        return any(_item_is_restricted(v) for v in item.values())
    if isinstance(item, list):
        return any(_item_is_restricted(v) for v in item)
    return isinstance(item, str) and _contains_restricted(item)


def _drop_restricted(items: list) -> list:
    kept = [i for i in items if not _item_is_restricted(i)]
    if len(kept) != len(items):
        print(f"Content filter dropped {len(items) - len(kept)} generated item(s)")
    return kept

FREE_MONTHLY_LIMIT = 2
PRO_MONTHLY_LIMIT = 30
MODEL_NAME = "gemini-3.8-flash"  # keep in sync with AiWordSetShared::kModelName

# Cost-control caps — this is the authoritative enforcement point (a modified
# client could otherwise send anything); keep in sync with
# AiWordSetShared::kMaxThemeLength / kMaxWordCount on the C++ side, which
# mirror these only to protect GeminiHelper's direct-call path.
MAX_THEME_LENGTH = 200
MAX_WORD_COUNT = 20

# Grammar rule-set generation's own limits — a separate feature with its own
# monthly quota bucket (see _handle_generate's usage_ref vs
# _handle_generate_rules' rule_usage_ref), so generating rule sets doesn't
# consume/share the word-set quota above. Keep MAX_QUESTION_COUNT in sync
# with AiRuleSetShared::kMaxQuestionCount on the C++ side.
RULE_FREE_MONTHLY_LIMIT = 2
RULE_PRO_MONTHLY_LIMIT = 30
MAX_QUESTION_COUNT = 20

# Firebase Auth UIDs exempt from the quota cap entirely (remaining reported
# as unlimited, no Firestore increment) — find yours in Firebase Console ->
# Authentication -> Users (the "User UID" column). Handy while testing so you
# don't burn through your own quota; anonymous sign-in means there's no email
# to allowlist by, only the per-install UID. Applies to both word-set and
# rule-set generation.
UNLIMITED_UIDS: set[str] = {
    # "your-anonymous-uid-here",
}

# Emails treated as Pro tier regardless of which Cloud Function URL (free or
# pro) the calling app was built to call — i.e. they get PRO_MONTHLY_LIMIT /
# RULE_PRO_MONTHLY_LIMIT instead of the Free limit, not literally uncapped
# like UNLIMITED_UIDS above. Sign-in is now mandatory Google sign-in (see
# firebaseAiHelper.h), so a verified ID token always carries an "email" claim.
PRO_EMAILS: set[str] = {
    "some@gmail",  
}


def _is_unlimited(decoded_token: dict) -> bool:
    return decoded_token.get("uid") in UNLIMITED_UIDS


def _apply_pro_override(decoded_token: dict, monthly_limit: int, pro_limit: int) -> int:
    email = decoded_token.get("email")
    return pro_limit if email and email in PRO_EMAILS else monthly_limit


def build_prompt(theme: str, from_lang: str, to_lang: str, word_count: int) -> str:
    count = max(1, min(word_count, MAX_WORD_COUNT))
    return (
        f'Generate exactly {count} vocabulary flashcards for a language learner on the theme "{theme}".\n'
        f'"expression" must be a single word or short phrase in {from_lang}.\n'
        f'"hint" must be its translation or definition in {to_lang}.\n'
        f'"exampleUsage" must be one short example sentence in {from_lang} that uses the expression.\n'
        'In "exampleUsage", wrap the expression exactly as it appears in the sentence (including '
        'any inflected or conjugated form) in double square brackets, e.g. "I use a [[spoon]] every day."\n'
        "Do not repeat words. Keep entries concise.\n"
        f"{CONTENT_RULES} If the theme asks for any of that, return an empty \"words\" array instead."
    )


# The example sentence would otherwise give away the very word a test asks
# for, so the expression in it is shown as one "*" per letter instead (spaces
# and punctuation kept: "la cuchara" -> "** *******"). build_prompt() asks
# Gemini to mark it as [[...]], which also catches inflected forms ("went"
# for "go"); a literal match on the expression is the fallback when it
# doesn't. Mirrors AiWordSetShared::maskExample on the C++ side, which
# re-applies it client-side — keep both identical (checked by
# tests/test_backend_parity.py).
_EXAMPLE_MARK_RE = re.compile(r"\[\[(.+?)\]\]")


# Thai, Lao, Myanmar, Khmer, Hiragana/Katakana, CJK ideographs (+ ext. A and
# compatibility). Keep in sync with AiWordSetShared's kUnspacedScripts.
_UNSPACED_SCRIPT_RANGES = (
    (0x0E00, 0x0EFF), (0x1000, 0x109F), (0x1780, 0x17FF), (0x3040, 0x30FF),
    (0x3400, 0x4DBF), (0x4E00, 0x9FFF), (0xF900, 0xFAFF),
)


def _is_unspaced_script(c: str) -> bool:
    cp = ord(c)
    return any(lo <= cp <= hi for lo, hi in _UNSPACED_SCRIPT_RANGES)


def _mask_letters(text: str) -> str:
    out = []
    for c in text:
        if unicodedata.category(c).startswith("M"):
            continue  # a combining accent belongs to the letter before it
        out.append("*" if c.isalnum() else c)
    return "".join(out)


def mask_example(example: str, expression: str) -> str:
    def mask_match(m):
        return _mask_letters(m.group(m.lastindex or 0))

    masked, marked = _EXAMPLE_MARK_RE.subn(mask_match, str(example))
    masked = masked.replace("[[", "").replace("]]", "")
    expression = str(expression).strip()
    if marked or not expression:
        return masked
    escaped = re.escape(expression)
    masked, found = re.subn(r"(?<!\w)" + escaped + r"(?!\w)", mask_match, masked, flags=re.IGNORECASE)
    if not found and any(_is_unspaced_script(c) for c in expression):
        # Scripts written without spaces never sit between word boundaries —
        # a plain substring match is the only option there. Never used for
        # spaced scripts, where it would mask "cat" inside "category".
        masked = re.sub(escaped, mask_match, masked, flags=re.IGNORECASE)
    return masked


def build_schema() -> dict:
    item = {
        "type": "OBJECT",
        "properties": {
            "expression": {"type": "STRING"},
            "hint": {"type": "STRING"},
            "exampleUsage": {"type": "STRING"},
        },
        "required": ["expression", "hint", "exampleUsage"],
    }
    return {
        "type": "OBJECT",
        "properties": {"words": {"type": "ARRAY", "items": item}},
        "required": ["words"],
    }


# A model asked for a hard number of each type sticks to it far more
# reliably than one asked to "mix" a single total — that instruction alone
# is exactly what produced an all-"gap" result in practice. The buffer below
# covers the few items per type that typically fail the client's parsing
# validation (a mismatched blank/answer count, an out-of-range correctIndex)
# and get dropped there — without it, every dropped item is a guaranteed
# shortfall against what the learner asked for. Only applied to a type
# actually requested (count > 0). Keep in sync with
# AiRuleSetShared::kPerTypeRequestBuffer (aiRuleSetShared.h/.cpp) on the C++
# side, which applies the identical logic to cap the result back down after
# parsing.
RULE_PER_TYPE_REQUEST_BUFFER = 2

# Time limits for one rule-set request (see _handle_generate_rules). A
# structured explanation with tables can take Gemini well over 30 s, so the
# function itself gets RULE_FUNCTION_TIMEOUT_SEC (the default is 60) and
# FirebaseAiHelper waits kRuleRequestTimeoutMs, both above
# RULE_GEMINI_BUDGET_SEC. Requests from apps before 2.6.0, which give up
# after 30 s, keep within LEGACY_RULE_GEMINI_BUDGET_SEC.
RULE_FUNCTION_TIMEOUT_SEC = 120
RULE_GEMINI_BUDGET_SEC = 100
LEGACY_RULE_GEMINI_BUDGET_SEC = 25
RULE_GEMINI_MIN_CALL_SEC = 15


def _clamp_count(count: int) -> int:
    return max(0, min(count, MAX_QUESTION_COUNT))


# Mirrors AiRuleSetShared::buildPrompt / buildResponseSchema (aiRuleSetShared.h
# / aiRuleSetShared.cpp) on the C++ side — keep the wording and shape in sync.
# The four counts are dialed in independently by the creator (one +/-
# control per question type in CreatingRuleSet.qml) rather than derived from
# one combined total. term_lang governs the generated question
# sentences/options/answers (the language being learned); explanation_lang
# governs the explanation ("theoryBlocks") — same split as build_prompt()'s
# from_lang/to_lang for word sets, so a learner can be quizzed in the target
# language while still reading the rule explanation in one they understand.
# include_theory lets the creator opt out of that explanation altogether
# (CreatingRuleSet.qml's "Explain grammar" toggle, on by default) — Gemini
# is asked to leave "theoryBlocks" as an empty array instead of spending
# output tokens on it. build_rule_schema's "theoryBlocks" stays required
# either way since an empty array already satisfies that.
# structured_theory=False asks for the plain "theory" paragraphs app versions
# before 2.6.0 read instead (see _handle_generate_rules) — only the
# structured form is mirrored on the C++ side.
def build_rule_prompt(theme: str, gap_count: int, mc_count: int, combo_count: int, dragdrop_count: int,
                       term_lang: str, explanation_lang: str, include_theory: bool = True,
                       structured_theory: bool = True) -> str:
    gap_count, mc_count, combo_count, dragdrop_count = (
        _clamp_count(gap_count), _clamp_count(mc_count), _clamp_count(combo_count), _clamp_count(dragdrop_count))

    def count_line(target: int) -> str:
        return f"{target + RULE_PER_TYPE_REQUEST_BUFFER}" if target > 0 else "0 (leave this array empty)"

    theory_line = (
        f'First write a clear, well-structured grammar explanation in "theoryBlocks", in {explanation_lang}, '
        "laid out like a page of a good grammar textbook. Each entry is one block whose "
        '"kind" is one of:\n'
        '- "heading": a heading in "text", with "level" 1 (the lesson title — exactly '
        "one, as the very first block), 2 (an optional short subtitle straight after the "
        "title) or 3 (a section heading).\n"
        '- "text": a paragraph in "text". Put key terms in **double asterisks** (bold) '
        "and example sentences in *single asterisks* (italic); start each list item on its "
        'own line with "- ", and use line breaks (\\n) to put each example on its own '
        'line. No other formatting — no "#", HTML, links or tables written as text.\n'
        '- "table": a table in "rows" (an array of rows, each an array of cell strings): '
        "the first row is the column headers, every row has the same number of cells, at "
        "most 4 columns and 8 rows. Cells may use **bold** and line breaks. Use one wherever "
        "forms line up side by side (endings, cases, conjugations, word pairs).\n"
        "Use 4 to 10 blocks: the title, a short introduction with examples, then 1 to 3 "
        "sections — include a table when the rule has forms that line up. Write example "
        f"sentences in {term_lang}, followed by a translation in {explanation_lang} in parentheses when the two "
        "languages differ. This is the only thing you write explaining the rule; do not "
        "describe or reference any images or audio.\n"
        if include_theory and structured_theory else
        f'First write a short, clear grammar explanation in "theory", in {explanation_lang}, as 1 '
        "to 4 short plain-text paragraphs (one paragraph per array entry) — this is the only "
        "thing you write explaining the rule; do not describe or reference any images or audio.\n"
        if include_theory else
        'Leave "theoryBlocks" as an empty array — no grammar explanation was requested.\n'
        if structured_theory else
        'Leave "theory" as an empty array — no grammar explanation was requested.\n'
    )

    return (
        f'Generate a grammar lesson for a language learner on the topic "{theme}".\n'
        f"{theory_line}"
        f"Then generate exactly this many entries in each of these four arrays, writing every "
        f"sentence, option and answer in {term_lang}:\n"
        f'- "gapQuestions": {count_line(gap_count)} entries, each a sentence in "text" with '
        'each blank written as exactly "___" (three underscores), and "answers" listing '
        "the correct word or short phrase for each blank in order, one entry per blank.\n"
        f'- "mcQuestions": {count_line(mc_count)} entries, each a question or '
        'sentence-with-blank in "text", 3 to 5 short "options", and a required zero-based '
        '"correctIndex" pointing at the single correct option.\n'
        f'- "comboQuestions": {count_line(combo_count)} entries, each a sentence in "text" '
        'with exactly ONE blank written as "___", 3 to 5 short "options" for that blank '
        '(to be picked from a dropdown), and a required zero-based "correctIndex".\n'
        f'- "dragdropQuestions": {count_line(dragdrop_count)} entries, each a sentence in '
        '"text" with exactly ONE blank written as "___", and 3 to 5 short "options" '
        "(draggable tiles): the correct one plus wrong-but-plausible decoys. Every option "
        "must be its own complete, grammatically well-formed word or short phrase that "
        "could stand alone in the blank on its own (e.g. a different verb, tense, or "
        "form) — never two options concatenated or merged into one tile, and never a "
        'fragment that only makes sense pasted next to the sentence. A required '
        'zero-based "correctIndex" points at the correct tile.\n'
        "Every mcQuestions/comboQuestions/dragdropQuestions entry must include "
        f'correctIndex. Keep sentences concise and strictly about "{theme}". Do not repeat '
        "the same sentence.\n"
        f"{CONTENT_RULES} If the topic asks for any of that, return every array empty instead."
    )


def _single_blank_item_schema() -> dict:
    # Shared by mc/combo/dragdrop — see aiRuleSetShared.h's header comment
    # for why all three are modeled identically for generation purposes.
    return {
        "type": "OBJECT",
        "properties": {
            "text": {"type": "STRING"},
            "options": {"type": "ARRAY", "items": {"type": "STRING"}},
            "correctIndex": {"type": "INTEGER"},
        },
        # "correctIndex" being schema-required (not merely listed under
        # "properties") is the actual fix here — see this section's comment
        # above and aiRuleSetShared.cpp's matching one: when it was only in
        # "properties", Gemini routinely omitted it, which dropped every one
        # of those items client-side and produced an all-"gap" result
        # despite the prompt explicitly asking for a mix.
        "required": ["text", "options", "correctIndex"],
    }


def _theory_block_schema() -> dict:
    # Mirrors aiRuleSetShared.cpp's theoryBlockSchema().
    return {
        "type": "OBJECT",
        "properties": {
            "kind": {"type": "STRING", "enum": ["heading", "text", "table"]},
            "text": {"type": "STRING"},
            "level": {"type": "INTEGER"},
            "rows": {"type": "ARRAY", "items": {"type": "ARRAY", "items": {"type": "STRING"}}},
        },
        "required": ["kind"],
    }


def build_rule_schema(structured_theory: bool = True) -> dict:
    gap_item = {
        "type": "OBJECT",
        "properties": {
            "text": {"type": "STRING"},
            "answers": {"type": "ARRAY", "items": {"type": "STRING"}},
        },
        "required": ["text", "answers"],
    }
    single_blank_item = _single_blank_item_schema()
    schema = {
        "type": "OBJECT",
        "properties": {
            "gapQuestions": {"type": "ARRAY", "items": gap_item},
            "mcQuestions": {"type": "ARRAY", "items": single_blank_item},
            "comboQuestions": {"type": "ARRAY", "items": single_blank_item},
            "dragdropQuestions": {"type": "ARRAY", "items": single_blank_item},
        },
    }
    theory_key = "theoryBlocks" if structured_theory else "theory"
    schema["properties"] = {
        theory_key: {"type": "ARRAY", "items": _theory_block_schema() if structured_theory else {"type": "STRING"}},
        **schema["properties"],
    }
    schema["required"] = [theory_key, "gapQuestions", "mcQuestions", "comboQuestions", "dragdropQuestions"]
    return schema


# Same caps and cleanup as aiRuleSetShared.cpp's parseTheoryBlocks(), which
# remains the authoritative mapping onto the app's blocks — this just keeps
# malformed or oversized blocks from being sent at all.
MAX_THEORY_BLOCKS = 16
MAX_TABLE_ROWS = 12
MAX_TABLE_COLUMNS = 6


def _theory_text(value) -> str:
    return (value if isinstance(value, str) else "").replace("\\n", "\n").strip()


def _clean_theory_blocks(blocks: list) -> list:
    cleaned = []
    for b in blocks:
        if len(cleaned) >= MAX_THEORY_BLOCKS:
            break
        if not isinstance(b, dict):
            continue
        kind = b.get("kind")
        if kind in ("heading", "text"):
            text = _theory_text(b.get("text"))
            if not text:
                continue
            block = {"kind": kind, "text": text}
            if kind == "heading":
                block["text"] = " ".join(text.split())
                try:
                    block["level"] = max(1, min(3, int(b.get("level", 3))))
                except (TypeError, ValueError):
                    block["level"] = 3
            cleaned.append(block)
        elif kind == "table":
            rows = []
            for r in b.get("rows") or []:
                if len(rows) >= MAX_TABLE_ROWS:
                    break
                cells = [_theory_text(c) for c in (r if isinstance(r, list) else [])][:MAX_TABLE_COLUMNS]
                if cells:
                    rows.append(cells)
            if len(rows) < 2:
                continue
            columns = max(len(r) for r in rows)
            cleaned.append({"kind": "table", "rows": [r + [""] * (columns - len(r)) for r in rows]})
    return cleaned


_BLANK_RUN = re.compile(r"_{2,}|\u2026{1,}|\[\s*\]|\(\s*\)")


def _clean_single_blank_item(q, require_single_blank: bool = False):
    """Normalizes one {text,options,correctIndex} item (mc/combo/dragdrop) and
    returns it, or None if the client's AiRuleSetShared::parseSingleBlankArray
    / parseRuleSet would discard it. Gemini doesn't always write the blank as
    exactly "___" (e.g. "____" or "______", which the client's plain
    substring count treats as zero or two blanks), so blank-like runs are
    rewritten to "___" first; correctIndex is also coerced when it comes
    back as a numeric string."""
    if not isinstance(q, dict):
        return None
    text = str(q.get("text", "")).strip()
    if not text:
        return None
    if require_single_blank or "___" in text:
        text = _BLANK_RUN.sub("___", text)
    if require_single_blank and text.count("___") != 1:
        return None
    options = q.get("options")
    if not isinstance(options, list):
        return None
    options = [str(o) for o in options]
    correct_index = q.get("correctIndex")
    if isinstance(correct_index, str) and correct_index.strip().lstrip("-").isdigit():
        correct_index = int(correct_index.strip())
    if (len(options) < 2 or isinstance(correct_index, bool) or not isinstance(correct_index, int)
            or not 0 <= correct_index < len(options)):
        return None
    return {**q, "text": text, "options": options, "correctIndex": correct_index}


def _clean_single_blank_list(questions: list, require_single_blank: bool = False) -> list:
    return [c for c in (_clean_single_blank_item(q, require_single_blank) for q in questions) if c]


def _valid_single_blank_count(questions: list, require_single_blank: bool = False) -> int:
    """Server-side mirror of the client's AiRuleSetShared::parseSingleBlankArray
    — used for mc/combo/dragdrop, which all share the {text,options,
    correctIndex} shape. Lets _handle_generate_rules judge whether a Gemini
    response is worth keeping or worth retrying; the client remains the
    source of truth for what actually gets parsed and saved.

    require_single_blank must be True for combo/dragdrop: the client's
    parseRuleSet additionally drops any combobox/dragdrop item whose "text"
    doesn't contain exactly one "___" — mc has no such requirement."""
    return len(_clean_single_blank_list(questions, require_single_blank))


def _valid_gap_count(gap_questions: list) -> int:
    n = 0
    for q in gap_questions:
        if not isinstance(q, dict):
            continue
        text = str(q.get("text", "")).strip()
        gap_count = text.count("___")
        answers = q.get("answers")
        if gap_count > 0 and isinstance(answers, list) and len(answers) == gap_count:
            n += 1
    return n


def _merge_question_lists(lists: list) -> list:
    """Concatenates one type's raw items across every retry attempt into a
    single list, instead of keeping only the single best-scoring attempt
    wholesale (see _handle_generate_rules). A narrow topic can make Gemini
    come up short on a *different* type in each attempt — e.g. attempt 1
    yields enough gap items but too few dropdown ones, attempt 2 the
    reverse — so combining them gets closer to the requested count than
    either attempt alone. The client (AiRuleSetShared::parseRuleSet) is
    still the source of truth for which items are actually valid; this only
    widens the pool it gets to choose from. Exact re-asks (same normalized
    text) are dropped so two attempts producing the identical sentence don't
    waste a slot that could've gone to something new."""
    merged = []
    seen = set()
    for items in lists:
        for item in items:
            if not isinstance(item, dict):
                continue
            key = str(item.get("text", "")).strip().lower()
            if key:
                if key in seen:
                    continue
                seen.add(key)
            merged.append(item)
    return merged


def call_gemini_json(prompt: str, schema: dict, api_key: str, deadline: float | None = None) -> dict:
    """deadline (a time.monotonic() value) caps both tries together; without
    one each try gets 25 s."""
    def timeout() -> float:
        return 25 if deadline is None else max(1.0, deadline - time.monotonic())

    url = f"https://generativelanguage.googleapis.com/v1beta/models/{MODEL_NAME}:generateContent"
    body = {
        "contents": [{"role": "user", "parts": [{"text": prompt}]}],
        "safetySettings": SAFETY_SETTINGS,
        "generationConfig": {
            "responseMimeType": "application/json",
            "responseSchema": schema,
        },
    }
    # Gemini occasionally returns a transient 503 under load even when the
    # shared key isn't actually rate-limited — one short-backoff retry
    # clears most of those before they ever reach the user as an error.
    try:
        resp = requests.post(url, params={"key": api_key}, json=body, timeout=timeout())
        resp.raise_for_status()
    except requests.exceptions.HTTPError as exc:
        status = exc.response.status_code if exc.response is not None else None
        if status not in (500, 503) or (deadline is not None and deadline - time.monotonic() < 10):
            raise
        print(f"Gemini call returned {status}, retrying once after backoff")
        time.sleep(1.5)
        resp = requests.post(url, params={"key": api_key}, json=body, timeout=timeout())
        resp.raise_for_status()
    data = resp.json()

    block_reason = (data.get("promptFeedback") or {}).get("blockReason")
    if block_reason:
        print(f"Gemini blocked the prompt: {block_reason}")
        raise ContentBlockedError(block_reason)
    candidates = data.get("candidates") or []
    if not candidates:
        raise RuntimeError("Gemini returned no result.")
    finish_reason = candidates[0].get("finishReason")
    if finish_reason in _BLOCKED_FINISH_REASONS:
        print(f"Gemini blocked the response: {finish_reason}")
        raise ContentBlockedError(finish_reason)
    parts = candidates[0].get("content", {}).get("parts") or []
    if not parts:
        raise RuntimeError("Gemini returned an empty response.")
    text = parts[0].get("text", "")
    return json.loads(text) or {}


def call_gemini(prompt: str, schema: dict, api_key: str) -> list:
    return call_gemini_json(prompt, schema, api_key).get("words") or []


def _json_response(payload: dict, status: int) -> https_fn.Response:
    return https_fn.Response(
        json.dumps(payload), status=status, content_type="application/json"
    )


def _month_key() -> str:
    return datetime.now(timezone.utc).strftime("%Y-%m")


def _reset_at_iso() -> str:
    """Midnight UTC on the 1st of next month — when the monthly doc key
    rolls over and a fresh count starts at 0."""
    now = datetime.now(timezone.utc)
    if now.month == 12:
        return datetime(now.year + 1, 1, 1, tzinfo=timezone.utc).isoformat()
    return datetime(now.year, now.month + 1, 1, tzinfo=timezone.utc).isoformat()


def _handle_generate(req: https_fn.Request, monthly_limit: int) -> https_fn.Response:
    if req.method != "POST":
        return _json_response({"code": "bad_request", "error": "Method not allowed"}, 405)

    auth_header = req.headers.get("Authorization", "")
    if not auth_header.startswith("Bearer "):
        return _json_response({"code": "unauthorized", "error": "Missing bearer token"}, 401)
    try:
        decoded = auth.verify_id_token(auth_header[len("Bearer "):])
    except Exception:
        return _json_response({"code": "unauthorized", "error": "Invalid or expired token"}, 401)
    uid = decoded["uid"]
    unlimited = _is_unlimited(decoded)
    monthly_limit = _apply_pro_override(decoded, monthly_limit, PRO_MONTHLY_LIMIT)

    body = req.get_json(silent=True) or {}
    reset_at = _reset_at_iso()

    db = firestore.client()
    usage_ref = db.collection("usage").document(uid).collection("months").document(_month_key())

    # Quota-only check (no generation, no Gemini call) — lets the app show
    # "N left this month" as soon as the dialog opens, not just after generating.
    if bool(body.get("checkOnly", False)):
        if unlimited:
            remaining = -1
        else:
            snapshot = usage_ref.get()
            count = snapshot.get("count") if snapshot.exists else 0
            remaining = max(0, monthly_limit - count)
        return _json_response({"remaining": remaining, "limit": monthly_limit, "resetAt": reset_at}, 200)

    theme = str(body.get("theme", "")).strip()
    from_lang = str(body.get("fromLanguage", "English")).strip() or "English"
    to_lang = str(body.get("toLanguage", "English")).strip() or "English"
    try:
        word_count = int(body.get("wordCount", 10))
    except (TypeError, ValueError):
        word_count = 10
    if not theme:
        return _json_response({"code": "theme_required", "error": "Theme is required"}, 400)
    if len(theme) > MAX_THEME_LENGTH:
        return _json_response({"code": "theme_too_long", "error": f"Theme is too long (max {MAX_THEME_LENGTH} characters)"}, 400)
    if _contains_restricted(theme):
        return _json_response({"code": "content_refused", "error": CONTENT_REFUSED_MESSAGE}, 422)

    if unlimited:
        remaining = -1
    else:
        transaction = db.transaction()

        @firestore.transactional
        def check_and_increment(tx: firestore.Transaction):
            snapshot = usage_ref.get(transaction=tx)
            count = snapshot.get("count") if snapshot.exists else 0
            if count >= monthly_limit:
                return None
            tx.set(usage_ref, {"count": count + 1, "updatedAt": firestore.SERVER_TIMESTAMP}, merge=True)
            return monthly_limit - (count + 1)

        remaining = check_and_increment(transaction)
        if remaining is None:
            return _json_response(
                {"code": "limit_reached", "error": f"Monthly limit of {monthly_limit} reached", "remaining": 0,
                 "limit": monthly_limit, "resetAt": reset_at},
                429,
            )

    try:
        words = call_gemini(
            build_prompt(theme, from_lang, to_lang, word_count),
            build_schema(),
            os.environ["GEMINI_API_KEY"],
        )
    except requests.exceptions.HTTPError as exc:
        # requests' HTTPError stringifies to the full request URL, which
        # includes the API key as a query param (?key=...) — _redact() strips
        # it before this ever reaches print()/Cloud Logging (never let {exc}
        # itself reach the client OR the logs).
        status = exc.response.status_code if exc.response is not None else 502
        print(f"Gemini call failed with status {status}: {_redact(exc)}")
        if status in (429, 503):
            # Gemini's own rate limit or transient unavailability — distinct
            # from the per-user Firestore cap above, since it affects every
            # user at once, not just this one.
            return _json_response(
                {"code": "ai_busy", "error": "The shared AI service is temporarily busy — please try again in a moment."},
                503,
            )
        return _json_response({"code": "ai_failed", "error": f"Gemini call failed (HTTP {status})."}, 502)
    except ContentBlockedError:
        return _json_response({"code": "content_refused", "error": CONTENT_REFUSED_MESSAGE, "remaining": remaining,
                               "limit": monthly_limit, "resetAt": reset_at}, 422)
    except Exception as exc:  # noqa: BLE001 — logged, not surfaced to the client
        print(f"Gemini call failed unexpectedly: {_redact(exc)}")
        return _json_response({"code": "ai_failed", "error": "Gemini call failed unexpectedly."}, 502)

    # CONTENT_RULES asks Gemini to return an empty list for a restricted
    # theme, so an empty result is most likely a refusal, not a malfunction.
    words = _drop_restricted(words)
    if not words:
        return _json_response({"code": "content_refused", "error": CONTENT_REFUSED_MESSAGE, "remaining": remaining,
                               "limit": monthly_limit, "resetAt": reset_at}, 422)
    # After the content filter, so it still sees the real words.
    for w in words:
        if isinstance(w, dict):
            w["exampleUsage"] = mask_example(w.get("exampleUsage", ""), w.get("expression", ""))

    return _json_response(
        {"words": words, "remaining": remaining, "limit": monthly_limit, "resetAt": reset_at}, 200
    )


def _handle_generate_rules(req: https_fn.Request, monthly_limit: int) -> https_fn.Response:
    if req.method != "POST":
        return _json_response({"code": "bad_request", "error": "Method not allowed"}, 405)

    auth_header = req.headers.get("Authorization", "")
    if not auth_header.startswith("Bearer "):
        return _json_response({"code": "unauthorized", "error": "Missing bearer token"}, 401)
    try:
        decoded = auth.verify_id_token(auth_header[len("Bearer "):])
    except Exception:
        return _json_response({"code": "unauthorized", "error": "Invalid or expired token"}, 401)
    uid = decoded["uid"]
    unlimited = _is_unlimited(decoded)
    monthly_limit = _apply_pro_override(decoded, monthly_limit, RULE_PRO_MONTHLY_LIMIT)

    body = req.get_json(silent=True) or {}
    reset_at = _reset_at_iso()

    # A separate bucket ("ruleMonths", not "months") from word-set generation
    # above — generating rule sets doesn't consume/share that quota.
    db = firestore.client()
    usage_ref = db.collection("usage").document(uid).collection("ruleMonths").document(_month_key())

    if bool(body.get("checkOnly", False)):
        if unlimited:
            remaining = -1
        else:
            snapshot = usage_ref.get()
            count = snapshot.get("count") if snapshot.exists else 0
            remaining = max(0, monthly_limit - count)
        return _json_response({"remaining": remaining, "limit": monthly_limit, "resetAt": reset_at}, 200)

    theme = str(body.get("theme", "")).strip()
    term_lang = str(body.get("termLanguage", "English")).strip() or "English"
    explanation_lang = str(body.get("explanationLanguage", "English")).strip() or "English"
    include_theory = bool(body.get("includeTheory", True))
    # Sent by app versions from 2.6.0 on, which render structured theory
    # (headings, formatting, tables). Older versions get the short plain
    # paragraphs they were built for — the structured form takes Gemini
    # long enough that it would overrun their 30 s request timeout.
    structured_theory = body.get("theoryFormat") == "blocks"

    def _int_field(key: str, default: int) -> int:
        try:
            return _clamp_count(int(body.get(key, default)))
        except (TypeError, ValueError):
            return default

    gap_target = _int_field("gapCount", 5)
    mc_target = _int_field("mcCount", 5)
    combo_target = _int_field("comboCount", 0)
    dragdrop_target = _int_field("dragdropCount", 0)
    if not theme:
        return _json_response({"code": "theme_required", "error": "Theme is required"}, 400)
    if len(theme) > MAX_THEME_LENGTH:
        return _json_response({"code": "theme_too_long", "error": f"Theme is too long (max {MAX_THEME_LENGTH} characters)"}, 400)
    if gap_target == 0 and mc_target == 0 and combo_target == 0 and dragdrop_target == 0:
        return _json_response({"code": "no_question_types", "error": "Set at least one question type above zero"}, 400)
    if _contains_restricted(theme):
        return _json_response({"code": "content_refused", "error": CONTENT_REFUSED_MESSAGE}, 422)

    if unlimited:
        remaining = -1
    else:
        transaction = db.transaction()

        @firestore.transactional
        def check_and_increment(tx: firestore.Transaction):
            snapshot = usage_ref.get(transaction=tx)
            count = snapshot.get("count") if snapshot.exists else 0
            if count >= monthly_limit:
                return None
            tx.set(usage_ref, {"count": count + 1, "updatedAt": firestore.SERVER_TIMESTAMP}, merge=True)
            return monthly_limit - (count + 1)

        remaining = check_and_increment(transaction)
        if remaining is None:
            return _json_response(
                {"code": "limit_reached", "error": f"Monthly limit of {monthly_limit} reached", "remaining": 0,
                 "limit": monthly_limit, "resetAt": reset_at},
                429,
            )

    # Even with an explicit per-type quota in the prompt, Gemini won't always
    # comply — one observed run returned every question as "gap" despite
    # being asked for an even split. A single call already retries once
    # internally for a transient HTTP error (see call_gemini_json); this is
    # a separate concept — the call *succeeds* but the *content* falls short
    # of what was asked for — so it gets its own retry, up to two attempts
    # total. Rather than keeping only whichever single attempt scored best
    # (which threw away a perfectly good item just because it happened to
    # land in the "losing" attempt), every successful attempt's items are
    # merged per type (see _merge_question_lists) — a narrow topic can make
    # Gemini fall short on a *different* type each time, so combining
    # attempts gets closer to the requested counts than either alone. This
    # costs at most one extra Gemini call, never an extra unit of the quota
    # already charged above.
    #
    # Both attempts share one time budget, kept inside the function's own
    # timeout (RULE_FUNCTION_TIMEOUT_SEC) and the app's request timeout: a
    # second attempt only starts if there's still room for a full Gemini
    # call, otherwise the first attempt's items are returned as they are.
    deadline = time.monotonic() + (RULE_GEMINI_BUDGET_SEC if structured_theory else LEGACY_RULE_GEMINI_BUDGET_SEC)
    attempts = []
    for attempt in range(2):
        time_left = deadline - time.monotonic()
        if attempt > 0 and time_left < RULE_GEMINI_MIN_CALL_SEC:
            print(f"Skipping a second rule-set attempt: only {time_left:.0f}s of the budget left")
            break
        try:
            candidate = call_gemini_json(
                build_rule_prompt(theme, gap_target, mc_target, combo_target, dragdrop_target,
                                   term_lang, explanation_lang, include_theory, structured_theory),
                build_rule_schema(structured_theory),
                os.environ["GEMINI_API_KEY"],
                deadline,
            )
        except requests.exceptions.HTTPError as exc:
            status = exc.response.status_code if exc.response is not None else 502
            print(f"Gemini call failed with status {status}: {_redact(exc)}")
            if attempt == 0 and status in (429, 503):
                continue  # transient/overloaded — worth one more try
            if attempts:
                break  # keep whatever the first attempt produced
            if status in (429, 503):
                return _json_response(
                    {"code": "ai_busy", "error": "The shared AI service is temporarily busy — please try again in a moment."},
                    503,
                )
            return _json_response({"code": "ai_failed", "error": f"Gemini call failed (HTTP {status})."}, 502)
        except ContentBlockedError:
            # A deliberate refusal, not a transient failure — retrying the
            # same prompt would only get refused again.
            return _json_response({"code": "content_refused", "error": CONTENT_REFUSED_MESSAGE, "remaining": remaining,
                                   "limit": monthly_limit, "resetAt": reset_at}, 422)
        except Exception as exc:  # noqa: BLE001 — logged, not surfaced to the client
            print(f"Gemini call failed unexpectedly: {_redact(exc)}")
            if attempt == 0:
                continue
            if attempts:
                break
            return _json_response({"code": "ai_failed", "error": "Gemini call failed unexpectedly."}, 502)
        else:
            attempts.append(candidate)
            gap_n = _valid_gap_count(candidate.get("gapQuestions") or [])
            mc_n = _valid_single_blank_count(candidate.get("mcQuestions") or [])
            combo_n = _valid_single_blank_count(candidate.get("comboQuestions") or [], require_single_blank=True)
            dragdrop_n = _valid_single_blank_count(candidate.get("dragdropQuestions") or [], require_single_blank=True)
            if (gap_n >= gap_target and mc_n >= mc_target
                    and combo_n >= combo_target and dragdrop_n >= dragdrop_target):
                break  # good enough — no need to spend a second Gemini call
            print(f"Rule-set generation attempt {attempt + 1} came up short "
                  f"(gap {gap_n}/{gap_target}, mc {mc_n}/{mc_target}, "
                  f"combo {combo_n}/{combo_target}, dragdrop {dragdrop_n}/{dragdrop_target})")
            for key in ("comboQuestions", "dragdropQuestions"):
                raw = candidate.get(key) or []
                if raw:
                    print(f"  raw {key} sample: {_redact(json.dumps(raw[:2], ensure_ascii=False))[:400]}")
    if not attempts:
        return _json_response({"code": "ai_failed", "error": "Gemini returned no usable content."}, 502)

    if structured_theory:
        theory = _drop_restricted(_clean_theory_blocks(
            next((a.get("theoryBlocks") for a in attempts if a.get("theoryBlocks")), []) or []))
    else:
        theory = _drop_restricted(next((a.get("theory") for a in attempts if a.get("theory")), []) or [])
    gap_questions = _drop_restricted(_merge_question_lists([a.get("gapQuestions") or [] for a in attempts]))
    mc_questions = _drop_restricted(_clean_single_blank_list(
        _merge_question_lists([a.get("mcQuestions") or [] for a in attempts])))
    combo_questions = _drop_restricted(_clean_single_blank_list(
        _merge_question_lists([a.get("comboQuestions") or [] for a in attempts]), require_single_blank=True))
    dragdrop_questions = _drop_restricted(_clean_single_blank_list(
        _merge_question_lists([a.get("dragdropQuestions") or [] for a in attempts]), require_single_blank=True))
    print(f"Rule-set generation result: gap {len(gap_questions)}/{gap_target}, mc {len(mc_questions)}/{mc_target}, "
          f"combo {len(combo_questions)}/{combo_target}, dragdrop {len(dragdrop_questions)}/{dragdrop_target}")
    if (not theory and not gap_questions and not mc_questions
            and not combo_questions and not dragdrop_questions):
        # See _handle_generate — an empty result is most likely a refusal.
        return _json_response({"code": "content_refused", "error": CONTENT_REFUSED_MESSAGE, "remaining": remaining,
                               "limit": monthly_limit, "resetAt": reset_at}, 422)

    return _json_response(
        {"theoryBlocks" if structured_theory else "theory": theory,
         "gapQuestions": gap_questions, "mcQuestions": mc_questions,
         "comboQuestions": combo_questions, "dragdropQuestions": dragdrop_questions,
         "remaining": remaining, "limit": monthly_limit, "resetAt": reset_at},
        200,
    )


REPORT_REASONS = {"sexual", "hateful", "violent", "profanity", "inaccurate", "other"}
MAX_REPORT_CONTENT_LENGTH = 20000
MAX_REPORT_COMMENT_LENGTH = 1000
MAX_REPORTS_PER_DAY = 20


def _handle_report(req: https_fn.Request) -> https_fn.Response:
    """In-app flagging of AI-generated content — Google Play's AI-Generated
    Content policy requires that users can report offensive output without
    leaving the app. Stores the report (with the flagged content itself, so
    it can be reviewed later even if the user deletes the set) in the
    "reports" Firestore collection; review them in Firebase Console ->
    Firestore -> reports. Takes the same Firebase Auth ID token as the
    generate functions, plus {kind: "wordSet"|"ruleSet", theme, content
    (the generated JSON as a string), reason (one of REPORT_REASONS),
    comment}."""
    if req.method != "POST":
        return _json_response({"code": "bad_request", "error": "Method not allowed"}, 405)

    auth_header = req.headers.get("Authorization", "")
    if not auth_header.startswith("Bearer "):
        return _json_response({"code": "unauthorized", "error": "Missing bearer token"}, 401)
    try:
        decoded = auth.verify_id_token(auth_header[len("Bearer "):])
    except Exception:
        return _json_response({"code": "unauthorized", "error": "Invalid or expired token"}, 401)
    uid = decoded["uid"]

    body = req.get_json(silent=True) or {}
    kind = str(body.get("kind", "")).strip()
    reason = str(body.get("reason", "")).strip()
    if kind not in ("wordSet", "ruleSet"):
        return _json_response({"code": "bad_request", "error": "Unknown content kind"}, 400)
    if reason not in REPORT_REASONS:
        return _json_response({"code": "bad_request", "error": "Unknown report reason"}, 400)

    db = firestore.client()
    day_key = datetime.now(timezone.utc).strftime("%Y-%m-%d")
    counter_ref = db.collection("reportCounts").document(uid).collection("days").document(day_key)
    transaction = db.transaction()

    @firestore.transactional
    def check_and_increment(tx: firestore.Transaction) -> bool:
        snapshot = counter_ref.get(transaction=tx)
        count = snapshot.get("count") if snapshot.exists else 0
        if count >= MAX_REPORTS_PER_DAY:
            return False
        tx.set(counter_ref, {"count": count + 1}, merge=True)
        return True

    if not check_and_increment(transaction):
        return _json_response({"code": "report_limit_reached", "error": "Too many reports today — please try again tomorrow."}, 429)

    db.collection("reports").add({
        "uid": uid,
        "email": decoded.get("email"),
        "kind": kind,
        "reason": reason,
        "theme": str(body.get("theme", ""))[:MAX_THEME_LENGTH],
        "content": str(body.get("content", ""))[:MAX_REPORT_CONTENT_LENGTH],
        "comment": str(body.get("comment", ""))[:MAX_REPORT_COMMENT_LENGTH],
        "status": "open",
        "createdAt": firestore.SERVER_TIMESTAMP,
    })
    print(f"AI content report filed: kind={kind} reason={reason}")
    return _json_response({"ok": True}, 200)


# Matches the "eur3" Firestore location (spans europe-west1 + europe-west4) —
# keeps every request's Firestore round-trip within the same region instead
# of crossing the Atlantic on top of the Gemini call. Change both together
# if you ever move the Firestore database elsewhere.
_COMMON_OPTIONS = dict(secrets=["GEMINI_API_KEY"], memory=options.MemoryOption.MB_256, region="europe-west1")


@https_fn.on_request(**_COMMON_OPTIONS)
def generate_word_set_free(req: https_fn.Request) -> https_fn.Response:
    return _handle_generate(req, FREE_MONTHLY_LIMIT)


@https_fn.on_request(**_COMMON_OPTIONS)
def generate_word_set_pro(req: https_fn.Request) -> https_fn.Response:
    return _handle_generate(req, PRO_MONTHLY_LIMIT)


@https_fn.on_request(**_COMMON_OPTIONS, timeout_sec=RULE_FUNCTION_TIMEOUT_SEC)
def generate_rule_set_free(req: https_fn.Request) -> https_fn.Response:
    return _handle_generate_rules(req, RULE_FREE_MONTHLY_LIMIT)


@https_fn.on_request(**_COMMON_OPTIONS, timeout_sec=RULE_FUNCTION_TIMEOUT_SEC)
def generate_rule_set_pro(req: https_fn.Request) -> https_fn.Response:
    return _handle_generate_rules(req, RULE_PRO_MONTHLY_LIMIT)


# No Gemini secret needed — this one never calls the model.
@https_fn.on_request(memory=options.MemoryOption.MB_256, region="europe-west1")
def report_ai_content(req: https_fn.Request) -> https_fn.Response:
    return _handle_report(req)


# Shared by both tiers (the 100 MB cap is the same). Bodies run up to
# backup.MAX_MEDIA_BYTES, hence the extra memory, and a slow mobile upload
# needs more than the default 60 s.
@https_fn.on_request(memory=options.MemoryOption.MB_512, region="europe-west1", timeout_sec=300)
def set_backup(req: https_fn.Request) -> https_fn.Response:
    return backup.handle_backup(req)
