#!/usr/bin/env python3
"""Deterministically refresh main handoff from the active PR without running PR code."""
import json
import os
from pathlib import Path
from urllib.parse import quote
from urllib.request import Request, urlopen

REPO = os.getenv("GITHUB_REPOSITORY", "taku077/c545d-recorder")
ROOT = Path(__file__).resolve().parents[1]
CONFIG = ROOT / "docs/ACTIVE_HANDOFF_CONFIG.json"
OUTPUT = ROOT / "docs/ACTIVE_HANDOFF.md"


MAX_SOURCE_BYTES = 8 * 1024 * 1024


def request(path, accept):
    headers = {"Accept": accept,
               "User-Agent": "c545d-handoff", "X-GitHub-Api-Version": "2022-11-28"}
    if os.getenv("GITHUB_TOKEN"):
        headers["Authorization"] = "Bearer " + os.environ["GITHUB_TOKEN"]
    return urlopen(Request("https://api.github.com" + path, headers=headers), timeout=30)


def api(path):
    with request(path, "application/vnd.github+json") as stream:
        return json.load(stream)


def read_source(sha):
    # The JSON Contents API omits base64 content for files above 1 MiB.
    # Read raw UTF-8 at the immutable commit, with a bounded allocation.
    path = f"/repos/{REPO}/contents/docs/HANDOFF_CURRENT.md?ref={quote(sha, safe='')}"
    with request(path, "application/vnd.github.raw+json") as stream:
        data = stream.read(MAX_SOURCE_BYTES + 1)
    if len(data) > MAX_SOURCE_BYTES:
        raise ValueError("Source handoff exceeds safety ceiling; archive at exact SHA before compacting")
    return data.decode("utf-8", errors="strict")


def extract_current(source, boundary, guard):
    marker = "<!-- CURRENT_HANDOFF_START:"
    pos = source.find(marker)
    if pos < 0:
        raise ValueError("Missing active handoff marker")
    start = source.find("\n", pos) + 1
    end = source.find(boundary, start)
    if start < 1 or end < 0:
        raise ValueError("Missing archive boundary; refusing to fall back to old current")
    current = source[start:end].strip()
    if guard and guard not in current:
        raise ValueError("Latest handoff lost required validated evidence")
    if len(current) <= 22000:
        if len(current) < 100:
            raise ValueError("Active handoff is empty")
        return current
    # Handoff history grows monotonically. It is not safe to abort all future
    # updates merely because the current section exceeded a fixed byte cap.
    # Preserve the full history at the exact-SHA source link and retain newest
    # complete, chronological UPDATE sections in the generated entry point.
    import re
    headers = list(re.finditer(r"(?m)^### UPDATE .+$", current))
    if not headers or headers[0].start() != 0:
        raise ValueError("Oversized handoff has no first UPDATE heading")
    chunks = [current[m.start():headers[i + 1].start() if i + 1 < len(headers)
                      else len(current)].strip()
              for i, m in enumerate(headers)]
    retained = []
    for chunk in chunks:
        if sum(map(len, retained)) + len(chunk) + 2 * len(retained) > 18000:
            break
        retained.append(chunk)
    if not retained:
        raise ValueError("Newest UPDATE section is unexpectedly long")
    excerpt = "\n\n".join(retained) + (
        "\n\nOlder UPDATE sections remain at the exact-commit source link "
        "above; do not treat their omission here as forgotten validation."
    )
    if guard and guard not in excerpt:
        # The full exact-SHA current section DID pass the required-evidence
        # check above. Do not permanently stop updating the central handoff
        # merely because newer UPDATE sections pushed that verified older
        # evidence outside the size-bounded excerpt. Keep the guard visible
        # and point to the authoritative full history; never invent a pass.
        excerpt += ("\n\nProtected evidence exists in the exact-commit full "
                    "handoff but was omitted from this size-limited excerpt: "
                    + guard + ". Read the verified snapshot source above.")
    return excerpt



def extract_branch_current(source, guard):
    import re
    marker = "<!-- CURRENT_HANDOFF_START:"
    if source.count(marker) != 1 or not guard or guard not in source:
        raise ValueError("Final branch handoff marker or protected evidence missing")
    current = source[source.index("\n", source.index(marker)) + 1:].strip()
    headings = list(re.finditer(r"(?m)^### .+$", current))
    if not headings or headings[0].start() != 0:
        raise ValueError("Missing newest final-branch heading")
    end = headings[1].start() if len(headings) > 1 else len(current)
    first = current[:end].strip()
    if not 100 <= len(first) <= 18000:
        raise ValueError("Newest final-branch section invalid")
    return first


def branch_snapshot(cfg):
    branch = cfg["active_branch"]
    workflow = cfg["active_workflow_path"]
    if not branch.startswith("release/") or not workflow.startswith(".github/workflows/"):
        raise ValueError("Invalid final branch/workflow config")
    ref = api(f"/repos/{REPO}/branches/{quote(branch, safe='')}")
    sha = ref["commit"]["sha"]
    if ref["name"] != branch:
        raise ValueError("Unexpected branch identity")
    current = extract_branch_current(read_source(sha), cfg["branch_required_evidence"])
    response = api(f"/repos/{REPO}/actions/runs?branch={quote(branch, safe='')}&per_page=100")
    runs = sorted((r for r in response["workflow_runs"]
                   if r["head_branch"] == branch and r["path"].split("@", 1)[0] == workflow
                   and r["head_repository"]["full_name"].lower() == REPO.lower()),
                  key=lambda r: (r["created_at"], r["id"]), reverse=True)
    entries = []
    for run in runs[:8]:
        outcome = run.get("conclusion") or run["status"]
        entries.append(f"| {run['head_sha']} | {outcome} | [#{run['id']}]({run['html_url']}) (attempt {run['run_attempt']}) |")
    if not entries:
        entries.append("| - | UNKNOWN (no matching run in returned page) | - |")
    if response["total_count"] > len(response["workflow_runs"]):
        entries.append("| - | Older runs not exhaustively listed | - |")
    details = []
    if runs:
        latest = runs[0]
        rid = latest["id"]
        jobs = api(f"/repos/{REPO}/actions/runs/{rid}/jobs?per_page=100")
        for job in jobs["jobs"]:
            for step in job.get("steps", []):
                if step.get("conclusion") == "failure":
                    name = step["name"].replace("\n", " ")
                    details.append(f"- Failed step: {name} — [job {job['id']}]({job['html_url']})")
        artifacts = api(f"/repos/{REPO}/actions/runs/{rid}/artifacts?per_page=100")
        for a in artifacts["artifacts"]:
            name = a["name"].replace("\n", " ")
            details.append(f"- Artifact {a['id']}: {name}; {a['size_in_bytes']} bytes; expired={a['expired']}; expires={a['expires_at']}; digest={a.get('digest') or 'unknown'}")
        if not artifacts["artifacts"]:
            details.append("- No artifacts returned for newest run at snapshot time.")
        if jobs["total_count"] > len(jobs["jobs"]) or artifacts["total_count"] > len(artifacts["artifacts"]):
            details.append("- Job/artifact listing incomplete; paginate before deciding.")
    return (
        "# C545D — ACTIVE DEVELOPMENT HANDOFF (FINAL PRODUCT)\n\n"
        "**最終製品用ブランチが正本。実験PR #62 は履歴であり再開対象ではない。**\n\n"
        f"- **Exact branch HEAD:** `{branch}` / `{sha}`\n"
        f"- **Verified snapshot source:** [HANDOFF_CURRENT.md](https://github.com/{REPO}/blob/{sha}/docs/HANDOFF_CURRENT.md)\n"
        f"- Historical experiment: [PR #{cfg['archived_experiment_pr']}](https://github.com/{REPO}/pull/{cfg['archived_experiment_pr']})\n\n"
        "## Recent final-product CI (newest first; exact tested SHA)\n\n"
        "A documentation-only HEAD can differ from the tested SHA. Do not treat an older successful run as current approval; compare intervening changes.\n\n"
        "| Tested SHA | Outcome | Run |\n|---|---|---|\n" + "\n".join(entries) + "\n\n"
        "## Latest run details\n\n" + "\n".join(details) + "\n\n"
        "## Current final-product checkpoint\n\n" + current + "\n\n"
        "## Resume rules (fail closed)\n\n"
        "Read the live final branch HEAD, exact source, newest CI attempt, failed jobs/logs and artifact availability before work. "
        "No experimental PR restart, extra user diagnostics, merge, deployment or scope expansion without explicit authorization. "
        "Hosted CI is not real Win10/Tapo verification. Do not infer successful recording from handoff refresh. "
        "Older sections remain at the exact source link.\n"
    )


def next_snapshot(cfg):
    number = cfg["next_development_pr_number"]
    branch = cfg["next_development_branch"]
    if branch == cfg["active_branch"]:
        raise ValueError("Stable and next-development branches must differ")
    pr = api(f"/repos/{REPO}/pulls/{number}")
    if (pr["state"] != "open" or pr["head"]["repo"]["full_name"].lower() != REPO.lower()
            or pr["head"]["ref"] != branch):
        raise ValueError("Unexpected next-development PR identity")
    sha = pr["head"]["sha"]
    current = extract_branch_current(read_source(sha), cfg["next_development_required_evidence"])
    response = api(f"/repos/{REPO}/actions/runs?branch={quote(branch, safe='')}&per_page=100")
    runs = sorted((r for r in response["workflow_runs"]
                   if r["head_branch"] == branch
                   and r["path"].split("@", 1)[0] == cfg["next_development_workflow_path"]
                   and r["head_repository"]["full_name"].lower() == REPO.lower()),
                  key=lambda r: (r["created_at"], r["id"]), reverse=True)
    entries = []
    for run in runs[:4]:
        outcome = run.get("conclusion") or run["status"]
        entries.append(f"- Tested SHA `{run['head_sha']}`: {outcome}, [#{run['id']}]({run['html_url']}) attempt {run['run_attempt']}")
    if not entries:
        entries.append("- No matching workflow in returned page; consult exact run links in checkpoint, not a PASS.")
    if response["total_count"] > len(response["workflow_runs"]):
        entries.append("- Older branch runs not exhaustively listed; use exact run links and paginate if needed.")
    return (
        "\n## Separate next-generation development (not deployed)\n\n"
        f"- [PR #{number}]({pr['html_url']}) — `{branch}` / `{sha}`\n"
        f"- [Exact next-development checkpoint](https://github.com/{REPO}/blob/{sha}/docs/HANDOFF_CURRENT.md)\n"
        + "\n".join(entries) + "\n\n" + current + "\n"
    )


def main():
    cfg = json.loads(CONFIG.read_text(encoding="utf-8"))
    if cfg.get("active_mode", "pr") == "branch":
        body = branch_snapshot(cfg)
        if "next_development_pr_number" in cfg:
            body = body.replace("最終製品用ブランチが正本。実験PR #62 は履歴であり再開対象ではない。",
                                "現行安定運用版と次期開発PRを分離する。次期開発は下記の限定承認範囲のみ。")
            body = body.replace("Historical experiment:", "Separate next-development PR:")
            body += next_snapshot(cfg)
        OUTPUT.write_text(body, encoding="utf-8", newline="\n")
        print("HANDOFF_OK final branch=" + cfg["active_branch"])
        return
    if cfg.get("active_mode", "pr") != "pr":
        raise ValueError("Unknown handoff mode")
    number = cfg["active_pr_number"]
    pr = api(f"/repos/{REPO}/pulls/{number}")
    if pr["head"]["repo"]["full_name"].lower() != REPO.lower():
        raise ValueError("Untrusted cross-repository PR; refusing to mirror")
    sha, branch = pr["head"]["sha"], pr["head"]["ref"]
    source = read_source(sha)
    current = extract_current(source, cfg["archive_heading_marker"], cfg.get("required_evidence", ""))
    response = api(f"/repos/{REPO}/actions/runs?head_sha={quote(sha)}&per_page=100")
    runs = response["workflow_runs"]
    incomplete = response["total_count"] > len(runs)
    runs = sorted((r for r in runs if r["head_sha"] == sha),
                  key=lambda r: (r["created_at"], r["id"]), reverse=True)
    entries = []
    for run in runs[:16]:
        title = run["name"].replace("|", "/").replace("\n", " ")
        outcome = run.get("conclusion") or run["status"]
        entries.append(f"| {title} | {run['event']} | {outcome} | [#{run['id']}]({run['html_url']}) (attempt {run['run_attempt']}) |")
    if not entries:
        entries = ["| Same-SHA CI not found | - | unknown | - |"]
    if incomplete or len(runs) > 16:
        entries.append("| Listing truncated; query exact SHA and paginate | - | unknown | - |")
    body = (
        "# C545D — ACTIVE DEVELOPMENT HANDOFF (AUTO-GENERATED)\n\n"
        "**Read this before the old main-branch HANDOFF_CURRENT.** "
        "The experiment branch is not installed on the user's recording PC.\n\n"
        f"- **Active PR:** [#{number}]({pr['html_url']}) / state `{pr['state']}`\n"
        f"- **Exact branch HEAD:** `{branch}` / `{sha}`\n"
        f"- **PR updated at (UTC):** `{pr['updated_at']}`\n"
        f"- **Verified snapshot source:** [HANDOFF_CURRENT.md at that commit](https://github.com/{REPO}/blob/{sha}/docs/HANDOFF_CURRENT.md)\n\n"
        "## CI runs at exactly this HEAD\n\n"
        "Handoff refresh success is not recorder-test success. This is a snapshot; "
        "verify the live run status and latest attempt. Documentation-only HEADs may have no recorder CI.\n\n"
        "| Workflow | Event | Outcome | Evidence |\n|---|---|---|---|\n"
        + "\n".join(entries) + "\n\n"
        "## Current development findings from the active PR\n\n"
        + current + "\n\n"
        "## Resume rules (fail closed)\n\n"
        f"[Handoff reliability protocol](https://github.com/{REPO}/blob/main/docs/HANDOFF_RELIABILITY.md).\n\n"
        "1. Compare the HEAD above against the current live PR HEAD; if different, re-read the live PR before using this snapshot.\n"
        "2. Verify both success and **latest failed** CI jobs; do not quietly regress to an earlier successful run.\n"
        "3. The 96.29% PrivateUsage improvement and zero handle delta in 16 cycles were **camera-free CI** results, not real-PC improvements.\n"
        "4. Do not deploy unverified DLLs, restart the active recorder, run new multi-hour host tests, or re-request completed WPA/ETL work.\n"
        "5. To switch projects or active PR, deliberately update ACTIVE_HANDOFF_CONFIG.json.\n\n"
        "This file is generated by tools/refresh_active_handoff.py, using API reads and the selected PR's existing public handoff.\n"
    )
    OUTPUT.write_text(body, encoding="utf-8", newline="\n")
    print(f"HANDOFF_OK PR={number} SHA={sha} runs={len(runs)}")


if __name__ == "__main__":
    main()
