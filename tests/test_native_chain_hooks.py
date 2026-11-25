"""A native chain must stop at every guest PC the executor observes."""
import re
import unittest
from pathlib import Path

GAMES = Path(__file__).resolve().parents[1] / "games"


def between(text, start, end):
    first = text.index(start)
    return text[first:text.index(end, first + len(start))]


def labels(text):
    return {int(value, 16) for value in re.findall(
        r"(?:\bcase\s+|PC\s*==\s*)0x([0-9A-Fa-f]+)", text)}


class NativeChainHooks(unittest.TestCase):
    def test_every_observed_pc_stops_a_chain(self):
        adapter = (GAMES / "step_adapter.c").read_text(encoding="utf-8")
        table = between(adapter, "observed_pcs[]={", "};")
        stops = {int(value, 16) for value in re.findall(r"0x([0-9A-Fa-f]+)", table)}
        observed = labels(between(adapter, "static void navigation_observe", "#endif"))
        observed |= labels(between(adapter, "static int retire(void", "static void entry(void)"))
        observed |= labels(between(
            (GAMES / "achievement_session.c").read_text(encoding="utf-8"),
            "void dyna_achievement_session_observe", "default:"))
        observed |= labels(between(
            (GAMES / "progress_runtime.h").read_text(encoding="utf-8"),
            "dyna_progress_runtime_before(uint32_t", "dyna_progress_runtime_observe(pc"))
        # RAM addresses never chain: only cartridge code spans are accepted.
        missing = sorted(pc for pc in observed - stops if pc < 0x400000)
        self.assertEqual([], [hex(pc) for pc in missing])
        self.assertGreater(len(observed), 90)


if __name__ == "__main__":
    unittest.main()
