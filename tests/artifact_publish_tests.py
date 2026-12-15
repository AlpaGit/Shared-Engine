from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import call, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
from artifact_publish import stage_artifact


class ArtifactPublishTests(unittest.TestCase):
    def setUp(self):
        self.directory = Path(tempfile.mkdtemp(prefix="shared-build-test-", dir=Path.cwd()))
        self.addCleanup(self.directory.rmdir)
        self.target = self.directory / "version.dll"
        self.addCleanup(self.target.unlink, missing_ok=True)
        self.target.write_bytes(b"previous build")

    def test_publishes_only_after_successful_validation(self):
        with stage_artifact(self.target) as staged:
            self.assertEqual(staged.name, self.target.name)
            self.assertEqual(staged.parent.parent, self.directory)
            staged.write_bytes(b"new build")
            self.assertEqual(self.target.read_bytes(), b"previous build")
        self.assertEqual(self.target.read_bytes(), b"new build")
        self.assertEqual(list(self.directory.iterdir()), [self.target])

    def test_rejected_candidate_preserves_previous_output(self):
        with self.assertRaisesRegex(ValueError, "invalid exports"):
            with stage_artifact(self.target) as staged:
                staged.write_bytes(b"invalid build")
                raise ValueError("invalid exports")
        self.assertEqual(self.target.read_bytes(), b"previous build")
        self.assertEqual(list(self.directory.iterdir()), [self.target])

    def test_missing_compiler_output_preserves_previous_output(self):
        with self.assertRaises(FileNotFoundError):
            with stage_artifact(self.target):
                pass
        self.assertEqual(self.target.read_bytes(), b"previous build")
        self.assertEqual(list(self.directory.iterdir()), [self.target])

    def test_temporary_windows_denial_retries_the_validated_candidate(self):
        error = PermissionError("access denied")
        error.winerror = 5
        with patch("artifact_publish.os.replace", side_effect=[error, None]) as replace:
            with patch("artifact_publish.time.sleep") as sleep:
                with stage_artifact(self.target) as staged:
                    staged.write_bytes(b"new build")
        self.assertEqual(replace.call_args_list, [call(staged, self.target)] * 2)
        sleep.assert_called_once()
        self.assertEqual(list(self.directory.iterdir()), [self.target])

    def test_file_still_in_use_after_retries_preserves_previous_output(self):
        error = PermissionError("in use")
        error.winerror = 32
        with patch("artifact_publish.os.replace", side_effect=error) as replace:
            with patch("artifact_publish.time.sleep") as sleep:
                with self.assertRaisesRegex(PermissionError, "in use"):
                    with stage_artifact(self.target) as staged:
                        staged.write_bytes(b"new build")
        self.assertEqual(replace.call_count, 5)
        self.assertEqual(sleep.call_count, 4)
        self.assertEqual(self.target.read_bytes(), b"previous build")
        self.assertEqual(list(self.directory.iterdir()), [self.target])

    def test_other_permission_denial_is_reported_immediately(self):
        with patch("artifact_publish.os.replace", side_effect=PermissionError("in use")) as replace:
            with self.assertRaisesRegex(PermissionError, "in use"):
                with stage_artifact(self.target) as staged:
                    staged.write_bytes(b"new build")
        replace.assert_called_once()
        self.assertEqual(self.target.read_bytes(), b"previous build")
        self.assertEqual(list(self.directory.iterdir()), [self.target])

    def test_two_candidates_have_separate_staging_paths(self):
        with stage_artifact(self.target) as first:
            first.write_bytes(b"first build")
            with stage_artifact(self.target) as second:
                second.write_bytes(b"second build")
                self.assertNotEqual(first, second)
            self.assertEqual(self.target.read_bytes(), b"second build")
        self.assertEqual(self.target.read_bytes(), b"first build")
        self.assertEqual(list(self.directory.iterdir()), [self.target])


if __name__ == "__main__":
    unittest.main()
