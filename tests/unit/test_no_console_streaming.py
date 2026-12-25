"""Fork contract: console streaming stays unavailable; so does PC streaming; capture remains."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[2]
QML = ROOT / "qml" / "Veyra"


class ConsoleStreamingExclusion(unittest.TestCase):
    def test_source_menus_exclude_console_streaming(self):
        for filename in ("HomePage.qml", "CineBar.qml", "MinimalPage.qml", "NodePage.qml", "ProPage.qml"):
            with self.subTest(filename=filename):
                text = (QML / filename).read_text(encoding="utf-8")
                self.assertNotIn('act: "ps5"', text)
                self.assertNotIn('act: "xbox"', text)
                self.assertIn('act: "capture"', text)
                self.assertNotIn('openMoonlightDialog', text)
                self.assertNotIn('act: "moonlight"', text)

    def test_settings_and_deep_links_exclude_console_streaming(self):
        settings = (QML / "SettingsPage.qml").read_text(encoding="utf-8")
        self.assertNotIn('{ id: "ps5",', settings)
        self.assertNotIn('{ id: "xbox",', settings)
        host = (QML / "DialogHost.qml").read_text(encoding="utf-8")
        self.assertIn('key === "ps5" || key === "ps5-pin" || key === "ps5-stop" || key === "xbox" || key === "moonlight"', host)

    def test_build_rejects_console_streaming(self):
        cmake = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn('if(VEYRA_ENABLE_REMOTEPLAY OR VEYRA_ENABLE_XBOX)', cmake)
        self.assertIn('This fork does not include PS5 Remote Play or Xbox Streaming', cmake)


if __name__ == "__main__":
    unittest.main()
