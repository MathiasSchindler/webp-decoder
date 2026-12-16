import hashlib
import io
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch


sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import prepare_commons_corpus as corpus


class AcquireOriginalTests(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.path = Path(scratch.name) / "originals" / "test.jpg"
        self.original = b"pinned bytes"
        self.source = {
            "id": "test",
            "url": "https://example.invalid/original.jpg",
            "bytes": len(self.original),
            "sha256": hashlib.sha256(self.original).hexdigest(),
        }

    def test_verified_download_is_reused_offline(self):
        with patch.object(corpus, "urlopen", return_value=io.BytesIO(self.original)) as opener:
            corpus.acquire(self.source, self.path, offline=False)
            corpus.acquire(self.source, self.path, offline=True)
        opener.assert_called_once()
        self.assertEqual(self.path.read_bytes(), self.original)

    def test_wrong_bytes_do_not_create_an_original(self):
        with patch.object(corpus, "urlopen", return_value=io.BytesIO(b"X" * len(self.original))):
            with self.assertRaisesRegex(ValueError, "SHA-256"):
                corpus.acquire(self.source, self.path, offline=False)
        self.assertFalse(self.path.exists())

    def test_corrupt_cached_original_is_not_overwritten(self):
        self.path.parent.mkdir()
        wrong = b"X" * len(self.original)
        self.path.write_bytes(wrong)
        with patch.object(corpus, "urlopen") as opener:
            with self.assertRaisesRegex(ValueError, "move it aside"):
                corpus.acquire(self.source, self.path, offline=False)
        opener.assert_not_called()
        self.assertEqual(self.path.read_bytes(), wrong)


if __name__ == "__main__":
    unittest.main()
