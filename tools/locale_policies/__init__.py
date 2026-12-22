"""Explicit language-policy registry; engine validation stays elsewhere."""

from .zh_sentence_endings import check_sentence_endings

POLICIES = {'zh': check_sentence_endings}


def check_locale(locale, entry):
    policy = POLICIES.get(locale.split('-', 1)[0].casefold())
    return policy(entry) if policy else []
