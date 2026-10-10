#!/usr/bin/env python3
"""Fails if functions/main.py has drifted from the C++ code it hand-ports.

Usage: test_backend_parity.py <path to backend_parity_dump>

main.py is imported with firebase_admin / firebase_functions / requests
stubbed out, so this runs without the Cloud Functions venv or credentials.
"""

import json
import os
import subprocess
import sys
import types
import unittest
from unittest import mock

FUNCTIONS_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "functions")


def _import_main():
    for name in ("firebase_admin", "firebase_functions", "requests"):
        sys.modules.setdefault(name, mock.MagicMock(name=name))
    sys.path.insert(0, FUNCTIONS_DIR)
    import main  # noqa: E402
    return main


main = _import_main()
DUMP = sys.argv.pop(1) if len(sys.argv) > 1 else None

# Unicode edge cases for the normalizer (accents, ß, Turkish dotted I,
# ligatures, full-width, CJK, Thai, leetspeak, punctuation runs) plus
# filter hits and near-misses.
TEXTS = [
    "Hello, World!", "Ça va très bien", "Straße", "İstanbul", "ﬁnance",
    "ＦＵＬＬＷＩＤＴＨ", "日本語のテスト", "ภาษาไทย", "s3x", "p0rn$tar", "h@ll0 w0rld",
    "Sexual   intercourse", "essex", "Ελληνικά ΣΊΣΥΦΟΣ", "naïve café", "x--y__z", "",
    "Kitchen utensils", "Animals at the farm", "pornography", "Ünïcödé", "Ǆemal",
]

WORD_PROMPTS = [
    {"theme": "Kitchen utensils", "from": 3, "to": 0, "count": 10},
    {"theme": "  padded theme  ", "from": 10, "to": 7, "count": 20},
]

RULE_PROMPTS = [
    {"theme": "Past simple", "gap": 3, "mc": 2, "combo": 0, "dragdrop": 1,
     "term": 0, "explanation": 10, "theory": True},
    {"theme": "Subjunctive", "gap": 0, "mc": 0, "combo": 4, "dragdrop": 0,
     "term": 3, "explanation": 3, "theory": False},
]


# Example sentences with the expression to hide: marked, unmarked, inflected,
# multi-word, accented (precomposed and combining), apostrophes, scripts
# without spaces, a near-miss substring, a letter outside the BMP.
MASKS = [
    {"example": "I use a [[spoon]] every day.", "expression": "spoon"},
    {"example": "Uso la [[cuchara]] y la [[Cuchara]].", "expression": "la cuchara"},
    {"example": "Yesterday I went home.", "expression": "went"},
    {"example": "The CAT sat on the mat.", "expression": "cat"},
    {"example": "A category of cats.", "expression": "cat"},
    {"example": "Mi piace [[l'acqua]] fresca.", "expression": "acqua"},
    {"example": "[[Café]] au lait", "expression": "café"},
    {"example": "Un cafe\u0301 noir.", "expression": "cafe\u0301"},
    {"example": "我喜欢吃苹果。", "expression": "苹果"},
    {"example": "ฉันชอบกินแอปเปิ้ล", "expression": "แอปเปิ้ล"},
    {"example": "Broken [[mark and more", "expression": "mark"},
    {"example": "No match here.", "expression": "zebra"},
    {"example": "𠀀 is rare", "expression": "𠀀"},
    {"example": "", "expression": "spoon"},
]


def _run_dump() -> dict:
    payload = json.dumps({"texts": TEXTS, "wordPrompts": WORD_PROMPTS, "rulePrompts": RULE_PROMPTS,
                          "masks": MASKS})
    out = subprocess.run([DUMP], input=payload.encode(), capture_output=True, check=True).stdout
    return json.loads(out)


class BackendParity(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.cpp = _run_dump()

    def test_constants(self):
        c = self.cpp["constants"]
        self.assertEqual(main.MODEL_NAME, c["wordModelName"])
        self.assertEqual(main.MODEL_NAME, c["ruleModelName"])
        self.assertEqual(main.MAX_THEME_LENGTH, c["wordMaxThemeLength"])
        self.assertEqual(main.MAX_THEME_LENGTH, c["ruleMaxThemeLength"])
        self.assertEqual(main.MAX_WORD_COUNT, c["maxWordCount"])
        self.assertEqual(main.MAX_QUESTION_COUNT, c["maxQuestionCount"])

    def test_schemas(self):
        self.assertEqual(main.build_schema(), self.cpp["wordSchema"])
        self.assertEqual(main.build_rule_schema(), self.cpp["ruleSchema"])

    def test_normalization(self):
        for text, tokens in zip(TEXTS, self.cpp["tokens"]):
            with self.subTest(text=text):
                self.assertEqual(main._normalize_tokens(text), tokens)

    def test_restricted(self):
        for text, restricted in zip(TEXTS, self.cpp["restricted"]):
            with self.subTest(text=text):
                self.assertEqual(main._contains_restricted(text), restricted)

    def test_word_prompts(self):
        # The client sends LanguageHelper::displayName() strings and the
        # server builds the prompt from those, so feed it the same names.
        for p, cpp in zip(WORD_PROMPTS, self.cpp["wordPrompts"]):
            with self.subTest(theme=p["theme"]):
                py = main.build_prompt(p["theme"].strip(), cpp["fromName"], cpp["toName"], p["count"])
                self.assertEqual(py, cpp["prompt"])

    def test_example_masking(self):
        for m, cpp in zip(MASKS, self.cpp["masks"]):
            with self.subTest(example=m["example"]):
                self.assertEqual(main.mask_example(m["example"], m["expression"]), cpp)

    def test_rule_prompts(self):
        for p, cpp in zip(RULE_PROMPTS, self.cpp["rulePrompts"]):
            with self.subTest(theme=p["theme"]):
                py = main.build_rule_prompt(p["theme"].strip(), p["gap"], p["mc"], p["combo"], p["dragdrop"],
                                            cpp["termName"], cpp["explanationName"], p["theory"])
                self.assertEqual(py, cpp["prompt"])


if __name__ == "__main__":
    if not DUMP:
        sys.exit("usage: test_backend_parity.py <backend_parity_dump>")
    unittest.main()
