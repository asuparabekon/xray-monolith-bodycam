"""Extraction failures must not replace existing acoustic inputs."""
import contextlib
import io
from pathlib import Path
import sys
import tempfile
import unittest
import zlib
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import xrdb_extract as db


class ExtractionTest(unittest.TestCase):
    def test_truncated_payload(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'archive.db'
            path.write_bytes(b'abc')
            self.assertEqual(db.archive_read(path, 3, 3, zlib.crc32(b'abc'), 0), (b'abc', True))
            with self.assertRaisesRegex(ValueError, 'truncated'):
                db.archive_read(path, 4, 4, 0, 0)

    def test_crc_preserves_existing(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / 'gamemtl.xr'
            output.write_bytes(b'original')
            registry = {'gamemtl.xr': ('archive', 'fixture.db', 'fixture', ('gamemtl.xr', 3, 3, 0, 0))}
            with patch.object(sys, 'argv', ['extract', directory, 'gamemtl.xr']), \
                 patch.object(db, 'mo2_layers', return_value=[]), \
                 patch.object(db, 'resolve', return_value=registry), \
                 patch.object(db, 'archive_read', return_value=(b'bad', False)):
                with self.assertRaisesRegex(ValueError, 'CRC'):
                    db.main()
            self.assertEqual(output.read_bytes(), b'original')

    def test_reject_paths_before_reading(self):
        for name in ('../escape', '/absolute', 'C:\\escape', 'levels/../../escape'):
            with self.subTest(name=name), patch.object(sys, 'argv', ['extract', 'unused', name]), \
                 patch.object(db, 'mo2_layers') as layers, contextlib.redirect_stderr(io.StringIO()):
                with self.assertRaises(SystemExit):
                    db.main()
                layers.assert_not_called()


if __name__ == '__main__':
    unittest.main()
