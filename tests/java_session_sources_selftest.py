#!/usr/bin/env python3
"""Regression checks for dependencies lost when splitting JavaSession.cpp."""

import re
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from check_session_sources import check, missing_log_include


class JavaSessionSourceTests(unittest.TestCase):
    def test_detects_missing_logging_declaration(self):
        self.assertTrue(missing_log_include('void F() { Log("java", "message"); }'))

    def test_accepts_direct_dependency(self):
        self.assertFalse(missing_log_include(
            '#include "util/Log.hpp"\nvoid F() { Log("java", "message"); }'))

    def test_rejects_commented_out_include(self):
        self.assertTrue(missing_log_include(
            '/*\n#include "util/Log.hpp"\n*/\nvoid F() { Log("java", "message"); }'))

    def test_ignores_documentation_and_literals(self):
        self.assertFalse(missing_log_include('// Log("java", "message");'))
        self.assertFalse(missing_log_include('/* Log(); */ const char* text = "Log(";'))

    def test_split_packet_handlers_cover_dispatch(self):
        directory = ROOT / "src/client/systems/multiplayer/java/shared"
        source = (directory / "packets" / "Dispatch.cpp").read_text()
        dispatch = source.split("bool GameSession::DecodeJavaPacket(", 1)[1]
        routes = re.findall(
            r"((?:\s+case 0x[0-9a-f]+:)+)\s+return DecodeJava(\w+)Packet\(id, in\);",
            dispatch,
        )
        self.assertEqual({name for _, name in routes}, {"Player", "Entities", "World", "Interface"})

        pattern = re.compile(r"^        case (0x[0-9a-f]+):", re.MULTILINE)
        for group, name in routes:
            with self.subTest(handler=name):
                handler = (directory / "packets" / (name + ".cpp")).read_text()
                self.assertCountEqual(pattern.findall(group), pattern.findall(handler))

    def test_all_java_session_sources_have_their_logging_dependency(self):
        self.assertEqual(check(ROOT), [])


if __name__ == "__main__":
    unittest.main()
