#!/usr/bin/env python3
"""Fast pronunciation/homophone post-correction for TR205 SenseVoice output.

No extra model or network call: exact aliases plus pinyin fuzzy matching over a
small domain lexicon. Runs in a few milliseconds per utterance.
"""
import logging
import re
import time

LOG = logging.getLogger("hermes-bridge")

# Common Mandarin fuzzy-pinyin equivalences (for non-native / slurred speech).
_FUZZY_INITIALS = (
    ("zh", "z"), ("ch", "c"), ("sh", "s"),
)
_FUZZY_SYLLABLE = {
    "ang": "an", "eng": "en", "ing": "in",
    "iang": "ian", "uang": "uan",
}


def _fuzzy_syllable(s):
    s = s.lower()
    for a, b in _FUZZY_INITIALS:
        if s.startswith(a):
            s = b + s[len(a):]
            break
    for a, b in _FUZZY_SYLLABLE.items():
        if s.endswith(a):
            s = s[:-len(a)] + b
            break
    # n/l and f/h initials are often merged in southern accents.
    if len(s) >= 2 and s[0] in ("n", "l"):
        s = "n" + s[1:]
    elif s.startswith("f"):
        s = "h" + s[1:]
    return s


def _edit_distance(a, b):
    if a == b:
        return 0
    if len(a) < len(b):
        a, b = b, a
    prev = list(range(len(b) + 1))
    for i, ca in enumerate(a, 1):
        cur = [i]
        for j, cb in enumerate(b, 1):
            cur.append(min(prev[j] + 1, cur[j - 1] + 1,
                           prev[j - 1] + (ca != cb)))
        prev = cur
    return prev[-1]


def _syllable_sim(a, b):
    if a == b:
        return 1.0
    if _fuzzy_syllable(a) == _fuzzy_syllable(b):
        return 0.9
    if _edit_distance(a, b) <= 1:
        return 0.75
    return 0.0


def _is_cjk(ch):
    return "一" <= ch <= "鿿"


class SttCorrector:
    def __init__(self, lexicon_path=None):
        self.lazy_pinyin = None
        self.aliases = []
        self.by_len = {}
        self.lengths = []
        self.enabled = False
        if not lexicon_path:
            return
        try:
            from pypinyin import lazy_pinyin
            self.lazy_pinyin = lazy_pinyin
        except Exception as exc:  # correction is optional
            LOG.warning("pypinyin unavailable, STT correction disabled: %s", exc)
            return
        try:
            self._load(lexicon_path)
            self.enabled = True
        except Exception as exc:
            LOG.warning("failed to load STT corrections: %s", exc)

    def _load(self, path):
        entries = set()
        with open(path, "r", encoding="utf-8") as f:
            for raw in f:
                line = raw.strip()
                if not line or line.startswith("#"):
                    continue
                if "=" in line:
                    wrong, right = line.split("=", 1)
                    wrong, right = wrong.strip(), right.strip()
                    if wrong and right:
                        self.aliases.append((wrong, right))
                        if right and all(_is_cjk(c) for c in right):
                            entries.add(right)
                else:
                    entries.add(line)
        # Longest aliases first so overlapping phrases behave predictably.
        self.aliases.sort(key=lambda x: len(x[0]), reverse=True)
        self._ascii_aliases = []
        for wrong, right in self.aliases:
            if wrong.isascii():
                pat = re.compile(r"(?<![A-Za-z0-9])" + re.escape(wrong) + r"(?![A-Za-z0-9])",
                                 re.IGNORECASE)
                self._ascii_aliases.append((pat, right))
        for word in sorted(entries):
            if len(word) < 2 or not all(_is_cjk(c) for c in word):
                continue
            py = tuple(self.lazy_pinyin(word))
            if len(py) != len(word):
                continue
            self.by_len.setdefault(len(word), []).append((word, py))
        self.lengths = sorted(self.by_len.keys(), reverse=True)
        # Warm pypinyin phrase tables at startup.
        self.lazy_pinyin("预热")
        LOG.info("STT corrections loaded: %d lexicon words, %d aliases",
                 sum(len(v) for v in self.by_len.values()), len(self.aliases))

    def _match_score(self, word_len, text_pys, entry_py):
        sims = [_syllable_sim(a, b) for a, b in zip(text_pys, entry_py)]
        if any(s == 0.0 for s in sims):
            return 0.0
        if word_len == 2:
            if any(s < 0.9 for s in sims):
                return 0.0
        else:
            if sum(1 for s in sims if s < 0.9) > 1:
                return 0.0
            if sum(sims) / len(sims) < 0.9:
                return 0.0
        return sum(sims) / len(sims)

    def _correct_cjk_run(self, run):
        if len(run) < 2:
            return run, False
        pys = self.lazy_pinyin(run)
        if len(pys) != len(run):
            return run, False
        out = []
        changed = False
        i = 0
        n = len(run)
        while i < n:
            best = None
            for L in self.lengths:
                if i + L > n:
                    continue
                slice_py = pys[i:i + L]
                for word, word_py in self.by_len[L]:
                    score = self._match_score(L, slice_py, word_py)
                    if score <= 0.0:
                        continue
                    if run[i:i + L] == word:
                        continue
                    if best is None or (score, L) > (best[0], best[1]):
                        best = (score, L, word)
            if best is not None:
                _, L, word = best
                out.append(word)
                i += L
                changed = True
            else:
                out.append(run[i])
                i += 1
        return "".join(out), changed

    def correct(self, text):
        if not self.enabled or not text:
            return text, 0.0
        t0 = time.perf_counter()
        out = text
        for pat, right in self._ascii_aliases:
            out = pat.sub(right, out)
        for wrong, right in self.aliases:
            if not wrong.isascii() and wrong in out:
                out = out.replace(wrong, right)
        # Pinyin correction on each contiguous CJK run.
        res = []
        i = 0
        while i < len(out):
            if _is_cjk(out[i]):
                j = i
                while j < len(out) and _is_cjk(out[j]):
                    j += 1
                fixed, _ = self._correct_cjk_run(out[i:j])
                res.append(fixed)
                i = j
            else:
                res.append(out[i])
                i += 1
        out = "".join(res)
        return out, (time.perf_counter() - t0) * 1000.0


if __name__ == "__main__":
    import sys
    c = SttCorrector(sys.argv[1] if len(sys.argv) > 1 else "stt_corrections.txt")
    for line in sys.stdin:
        line = line.rstrip("\n")
        if not line:
            continue
        fixed, ms = c.correct(line)
        print(f"{ms:5.2f}ms | {line}  ->  {fixed}")