# Codex Cloud 導入手順・モデル選択 v1.1
2026-12-03 JST. Recommendation, not measured account usage. Development remains paused. No changes to recorder PC.

## Setup (new cloud environment)
1. Sign in to Codex with current ChatGPT account. Use web or desktop Codex; choose Work in > Cloud, Select environment > Create environment (or Settings > Codex Cloud > Environments). UI labels may vary.
2. Connect GitHub and select taku077/c545d-recorder only. Existing repo, not new repo. Name C545D-Recorder-Cloud. Choose actual development branch investigate/c545d-status-only-monitor-20261120 / PR62; if UI defaults to main, verify correct checkout in task before proceeding. Never merge to make docs visible.
3. Setup prompt: "Prepare a minimal cloud environment for this Windows recorder repository. Use Git/Python3/C compiler for targeted local checks, existing GitHub-hosted Windows CI for native Windows verification. Do not build all historical experiments, modify source/CI, connect to camera, start recorder, or run long tests. Verify exact branch/HEAD. Report access and missing tools only." Use allowed normal permissions; do not copy tokens/RTSP secrets to prompt. No local/self-hosted runner on recording PC.
4. Review setup report, scope/network/credential settings, publish environment. Start a new cloud task using published environment. Existing docs/AGENTS loaded from active branch; no chat archive upload needed. Use PROMPTS.md P0, read-only. Confirm actual git HEAD, CI log/artifact access and missing capabilities. Do not modify code, push, dispatch or install.
5. Record P0 usage before/after, observed quality and missing access. Return summary to ChatGPT for review. Only then authorize P1 separately, normal permission required; if denied report exact blocker, no bypass.
Official https://help.openai.com/en/articles/20001545-using-codex-cloud ; https://learn.chatgpt.com/docs/environments/cloud-environments . Cloud task state retention is not permanent; preserve approved work in Git. Do not assume GitHub Actions write/log access merely from repository connection.

## Current controlling workflow (2026-12-05)
Owner workflow (2026-12-05, controlling): ChatGPT/GPT chat is the default for research, implementation, GitHub changes and CI analysis/execution wherever capable. Codex is an occasional, explicitly owner-authorized exception because its usage allowance is constrained; a one-off authorization is not a permanent migration. Every Codex handoff must state a specific available model, reasoning effort and Standard speed, optimizing accepted work per allowance. Start with GPT-6.2 Sol Medium Standard (Low for simple tasks), escalate to High or Astra Low/Medium only for a specific justified hard problem; never default to Astra Extra High, Fast/Ultrafast, fan-out or purchases. Reuse prior work; verify current official model availability and cost guidance. Do not propose Work or automatic transfer. User decides continuation/termination; no blind retries or deployment waiver.

## Model strategy (as of 2026-12-03)
Default GPT-6.2 Sol / Medium / Standard speed. If unavailable use GPT-6.1 Sol Medium. Avoid Fast and Ultrafast for personal budget. Luna Low/Medium for bounded log parsing, table generation and routine checks only; Terra Medium for simple scoped code changes if available. Do not delegate complex lifecycle/synchronization/ABI correctness solely to cheapest model.
| Phase | Recommended | Reason |
| P0 | GPT-6.2 Sol Low (or Medium if unavailable) | initial capability and branch validation; focused task |
| P1 | GPT-6.2 Sol Medium | external stop implementation/verification |
| P2 | GPT-6.2 Sol Medium; High on specific complex state/ownership issue | integration and race tests |
| P3 | GPT-6.2 Sol Medium; Astra Low/Medium only for hard evidence-backed sync root cause | clock and resource tests |
| P4 | GPT-6.2 Sol Medium; Astra Medium for focused final ABI/ownership review if justified | integration and exact packaging |
| P5/P6 | ChatGPT analysis, Sol Medium for necessary code fixes | host data and release judgment |
Escalation: verify source/access and task scope first. If failure due to missing permissions or safety decision, model upgrade is not a solution. If genuine difficult bug after targeted Sol test, use High or Astra Low/Medium as a bounded task. No Extra High/Max as default. Stop after phase or two materially different unsuccessful attempts without new evidence. No automatic multi-agent fan-out, excessive context, repeated full CI or credit purchase.

## Published credit rates (Standard, per million tokens)
| Model | Input | Cached input | Output |
| GPT-6.2 Astra | 200 | 10 | 1000 |
| GPT-6.2 Sol | 50 | 2.5 | 250 |
| GPT-6.1 Sol | 50 | 2.5 | 250 |
| GPT-6.1 Terra | 25 | 1.25 | 125 |
| GPT-6 Luna | 2.5 | 0.25 | 12.5 |
Same token quantities Sol costs 1/4 of Astra, Terra 1/2 of Sol, Luna 1/20 of Sol for uncached input/output (cached Luna 1/10). These are purchased-credit rates, NOT fixed subscription allowance ratios, actual tokens/tasks differ. Plus local message estimates per5h (not cloud task counts): 6.2 Astra6–50, 6.2 Sol17–180, 6.1 Terra35–285, Luna350–3000. Actual plan and model availability vary. 6.2 Fast generally 2x included usage; Ultrafast where eligible 6x included; temporary Business promotion not assumed for personal plan. Use Standard. Sources https://learn.chatgpt.com/docs/pricing?codex-pricing-plans=individual ; https://developers.openai.com/api/docs/guides/model-selection ; https://help.openai.com/en/articles/20001275-chatgpt-work-and-codex .
Before each phase, Settings > Usage check remaining allowance, resets, credits; Codex desktop Settings > Usage & billing > Analytics when available. Disable automatic reload if not desired; existing credit balance can be used automatically after included allowance, prompt is not a billing control. Do not purchase or change plan for trial. Record model, reasoning, speed, before/after allowance, accepted gates, attempts, elapsed time, rework. Evaluate cost per accepted gate, not speed/number of replies. No exact savings claimed; adapt only after actual observations. Source https://help.openai.com/en/articles/12642688-using-credits-for-flexible-usage-in-chatgpt-personal-plans .
