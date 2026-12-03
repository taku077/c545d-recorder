"""No-network regression tests: an old handoff must never replace newer active evidence."""
import importlib.util
import io
from unittest.mock import patch
import unittest
from pathlib import Path

SRC = Path(__file__).resolve().parents[1] / "tools/refresh_active_handoff.py"
spec = importlib.util.spec_from_file_location("refresh_active_handoff", SRC)
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)

BOUNDARY = "## CURRENT 2026-11-18 JST — ETL自動オフライン解析ツール完成、実機レポート待ち"
SAMPLE = ("# project\n<!-- CURRENT_HANDOFF_START: current -->\n"
          "### 2026-11-19 latest\n96.29% private improvement; regression tested by exact HEAD\nKey handles controlled by weakref and UTF16 allocation ownership fix\n"
          + BOUNDARY + "\nOLD: ETL WAIT\n")

class TestHandoff(unittest.TestCase):
    def test_raw_exact_sha_above_base64_limit(self):
        sha = 'a' * 40
        source = ('日本語 evidence\n' * 100000).encode('utf-8')
        self.assertGreater(len(source), 1024 * 1024)
        with patch.object(module, 'request', return_value=io.BytesIO(source)) as request:
            self.assertEqual(module.read_source(sha), source.decode('utf-8'))
        request.assert_called_once_with(
            f'/repos/{module.REPO}/contents/docs/HANDOFF_CURRENT.md?ref={sha}',
            'application/vnd.github.raw+json')

    def test_source_ceiling(self):
        with patch.object(module, 'MAX_SOURCE_BYTES', 16), patch.object(
                module, 'request', return_value=io.BytesIO(b'x' * 17)):
            with self.assertRaisesRegex(ValueError, 'safety ceiling'):
                module.read_source('a' * 40)

    def test_invalid_utf8_never_silently_replaced(self):
        with patch.object(module, 'request', return_value=io.BytesIO(b'\xff')):
            with self.assertRaises(UnicodeDecodeError):
                module.read_source('a' * 40)

    def test_current_excludes_stale_archive(self):
        actual = module.extract_current(SAMPLE, BOUNDARY, "96.29%")
        self.assertIn("96.29%", actual)
        self.assertNotIn("ETL WAIT", actual)

    def test_missing_verified_evidence_fails_closed(self):
        with self.assertRaises(ValueError):
            module.extract_current(SAMPLE.replace("96.29%", "unknown"), BOUNDARY, "96.29%")

    def test_missing_archive_boundary_fails_closed(self):
        with self.assertRaises(ValueError):
            module.extract_current(SAMPLE, "nonexistent", "96.29%")

    def test_missing_current_marker_fails_closed(self):
        with self.assertRaises(ValueError):
            module.extract_current("old docs only", BOUNDARY, "96.29%")

    def test_oversized_handoff_keeps_newest_complete_sections(self):
        newest = ("### UPDATE 2026-11-19 latest\n96.29% verified\n"
                  + "Latest critical result in synthetic Windows CI.\n")
        old = "### UPDATE older\n" + "stale details in archived history.\n" * 900
        sample = ("<!-- CURRENT_HANDOFF_START: current -->\n"
                  + newest + old + "\n" + BOUNDARY)
        actual = module.extract_current(sample, BOUNDARY, "96.29%")
        self.assertIn("Latest critical result", actual)
        self.assertNotIn("stale details", actual)
        self.assertIn("Older UPDATE sections remain", actual)

    def test_oversized_newest_update_fails_closed(self):
        huge = ("<!-- CURRENT_HANDOFF_START: current -->\n"
                "### UPDATE 2026-11-19\n96.29%\n" + "x" * 23000
                + "\n" + BOUNDARY)
        with self.assertRaisesRegex(ValueError, "Newest UPDATE section"):
            module.extract_current(huge, BOUNDARY, "96.29%")

    def test_guard_from_older_current_section_survives_excerpt_rotation(self):
        # New updates are allowed to displace older proved experiments from
        # the 18K summary, but the exact-SHA source already confirmed their
        # presence. Keep the guard referent instead of freezing main forever.
        guard = "CORE_ONLY_MSVC_64_AB_VERIFIED"
        latest = ("### UPDATE 2026-11-21 newest\n"
                  + "current safe host plan and CI state.\n" * 390)
        older = ("### UPDATE 2026-11-20 older verified\n"
                 + guard + "\n"
                 + "historical details already verified.\n" * 310)
        sample = ("<!-- CURRENT_HANDOFF_START: current -->\n"
                  + latest + older + "\n" + BOUNDARY)
        result = module.extract_current(sample, BOUNDARY, guard)
        self.assertIn("### UPDATE 2026-11-21 newest", result)
        self.assertIn("Protected evidence exists in the exact-commit full", result)
        self.assertIn(guard, result)
        self.assertNotIn("historical details already verified.", result)

class TestFinalBranchHandoff(unittest.TestCase):
    def test_final_first_section_only(self):
        guard = "FINAL SCOPE 2026-12-04"
        first = "### " + guard + "\n" + "final product evidence " * 10
        source = "<!-- CURRENT_HANDOFF_START: current -->\n" + first + "\n### UPDATE old\nSTALE"
        self.assertEqual(module.extract_branch_current(source, guard), first.strip())
        self.assertNotIn("STALE", module.extract_branch_current(source, guard))

    def test_final_missing_guard_rejected(self):
        with self.assertRaises(ValueError):
            module.extract_branch_current("<!-- CURRENT_HANDOFF_START: current -->\n### UPDATE old\n" + "x"*200, "FINAL SCOPE")

    def test_branch_mode_keeps_tested_sha_separate(self):
        cfg = dict(active_branch="release/final", active_workflow_path=".github/workflows/final.yml",
                   branch_required_evidence="FINAL SCOPE", archived_experiment_pr=62)
        run = dict(head_branch="release/final", head_sha="b"*40, path=cfg["active_workflow_path"],
                   head_repository={"full_name":module.REPO}, created_at="2026-12-04", id=1,
                   status="completed", conclusion="failure", run_attempt=2, html_url="https://github.com/run")
        replies = [dict(name="release/final",commit={"sha":"a"*40}),
                   dict(workflow_runs=[run],total_count=1),
                   dict(jobs=[],total_count=0),dict(artifacts=[],total_count=0)]
        source = "<!-- CURRENT_HANDOFF_START: current -->\n### FINAL SCOPE\n" + "current evidence " * 10
        with patch.object(module,"api",side_effect=replies), patch.object(module,"read_source",return_value=source):
            result=module.branch_snapshot(cfg)
        self.assertIn("a"*40,result)
        self.assertIn("b"*40,result)
        self.assertIn("failure",result)
        self.assertIn("attempt 2",result)
        self.assertIn("No artifacts returned",result)

class TestNextDevelopmentHandoff(unittest.TestCase):
    def test_separate_next_head_and_failure(self):
        cfg = dict(active_branch="release/final",next_development_pr_number=62,
                   next_development_branch="investigate/next",next_development_workflow_path=".github/workflows/next.yml",
                   next_development_required_evidence="approved scope")
        pr = dict(state="open",head=dict(repo=dict(full_name=module.REPO),ref="investigate/next",sha="n"*40),html_url="https://github.com/pr")
        run = dict(head_branch="investigate/next",head_sha="t"*40,path=cfg["next_development_workflow_path"],
                   head_repository=dict(full_name=module.REPO),created_at="2026-12-04",id=62,status="completed",conclusion="failure",
                   html_url="https://github.com/run",run_attempt=1)
        source = "<!-- CURRENT_HANDOFF_START: current -->\n### approved scope\n" + "next checkpoint "*10
        with patch.object(module,"api",side_effect=[pr,dict(workflow_runs=[run],total_count=1)]), patch.object(module,"read_source",return_value=source):
            result=module.next_snapshot(cfg)
        self.assertIn("not deployed",result)
        self.assertIn("n"*40,result)
        self.assertIn("t"*40,result)
        self.assertIn("failure",result)

    def test_same_branch_refused(self):
        with self.assertRaises(ValueError):
            module.next_snapshot(dict(active_branch="release/final",next_development_branch="release/final",next_development_pr_number=62))

if __name__ == "__main__":
    unittest.main()
