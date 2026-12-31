import tempfile
import unittest
import zipfile
from pathlib import Path

from check_package import ROOT, WALLETS, check

HERE = Path(__file__).resolve().parent
PIN = (HERE.parents[1] / ROOT).read_bytes()


class PackageTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.app = Path(tmp.name)
        for name in [*WALLETS.values(), "tri-update-verifier", "tri-update-verifier.exe",
                     "tri-update-coordinator.exe"]:
            (self.app / name).write_bytes(b"stub")
        self.root = self.app / ROOT
        self.root.parent.mkdir()
        self.root.write_bytes(PIN)

    def packages(self):
        for platform in WALLETS:
            yield platform, self.app
        archive = self.app / "wallet.zip"
        with zipfile.ZipFile(archive, "w") as z:
            for f in self.app.rglob("*"):
                if f.is_file() and f != archive:
                    z.writestr(f.relative_to(self.app).as_posix().replace("/", "\\"), f.read_bytes())
        yield "windows", archive

    def test_exact_root(self):
        for platform, path in self.packages():
            check(platform, path)

    def test_bad_roots(self):
        fixture = HERE / "fixtures/triangles_v5/valid/root.json"
        for data in (None, b"", PIN[:-1], PIN.replace(b"\n", b"\r\n"), fixture.read_bytes()):
            if data is None:
                self.root.unlink()
            else:
                self.root.write_bytes(data)
            for platform, path in self.packages():
                with self.subTest(platform=platform, path=path, length=data and len(data)):
                    with self.assertRaises(ValueError):
                        check(platform, path)

    def test_inventory_omission(self):
        manifest = self.app / "setup.exe.managed.json"
        manifest.write_text('{"files":[]}')
        with self.assertRaisesRegex(ValueError, "inventory"):
            check("windows", self.app, manifest)

    def test_missing_verifier(self):
        (self.app / "tri-update-verifier").unlink()
        with self.assertRaisesRegex(ValueError, "verifier"):
            check("linux", self.app)


if __name__ == "__main__":
    unittest.main()
