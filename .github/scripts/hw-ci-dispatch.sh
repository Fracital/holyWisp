#!/usr/bin/env bash
# Dispatch a commit to the holywisp-ci C11 engine (https://ci.eli.gift) and wait
# for the run to reach a terminal state. Secrets are read from environment
# variables inside python3 and passed to curl via a 0600 temp header file so
# they never appear in process arguments or workflow logs.

set -euo pipefail

CI_URL="${HW_CI_URL:-https://ci.eli.gift}"
CI_URL="${CI_URL%/}"
REPO="${GITHUB_REPOSITORY:?GITHUB_REPOSITORY is required}"
EVENT="${GITHUB_EVENT_NAME:-push}"
SHA="${GITHUB_SHA:?GITHUB_SHA is required}"
BRANCH="${GITHUB_REF_NAME:-master}"
STEPS="${HW_CI_STEPS:-}"
TIMEOUT_S="${HW_CI_TIMEOUT_S:-900}"
POLL_S="${HW_CI_POLL_S:-5}"
DRY_RUN="${HW_CI_DRY_RUN:-0}"

# For pull_request events, hw_ci_evaluate_webhook inspects head.sha and head.ref.
if [ "$EVENT" = "pull_request" ]; then
  SHA="${PR_HEAD_SHA:-$SHA}"
  BRANCH="${PR_HEAD_REF:-$BRANCH}"
fi

tmp_dir="$(mktemp -d)"
trap 'rm -rf "$tmp_dir"' EXIT
chmod 700 "$tmp_dir"

echo "holywisp-ci: checking engine health at ${CI_URL}/health"
if [ "$DRY_RUN" != "1" ]; then
  curl -fsS -m 10 "${CI_URL}/health" >/dev/null
fi

run_id=""
target_url=""

trigger_via_api() {
  local body_file="${tmp_dir}/api_body.json"
  local hdr_file="${tmp_dir}/api_headers.txt"
  local resp_file="${tmp_dir}/api_resp.json"

  REPO="$REPO" BRANCH="$BRANCH" SHA="$SHA" STEPS="$STEPS" python3 - "$body_file" "$hdr_file" <<'PY'
import json, os, sys
body_path, hdr_path = sys.argv[1], sys.argv[2]
payload = {
    "repo": os.environ["REPO"],
    "branch": os.environ["BRANCH"],
    "sha": os.environ["SHA"],
}
steps = os.environ.get("STEPS", "").strip()
if steps:
    payload["steps"] = steps
with open(body_path, "w", encoding="utf-8") as f:
    json.dump(payload, f, separators=(",", ":"))
token = os.environ["HW_CI_API_TOKEN"].strip()
with open(hdr_path, "w", encoding="utf-8") as f:
    f.write(f"Authorization: Bearer {token}\n")
    f.write("Content-Type: application/json\n")
PY
  chmod 600 "$hdr_file"

  if [ "$DRY_RUN" = "1" ]; then
    echo "holywisp-ci: dry-run API payload=$(cat "$body_file")"
    return 0
  fi

  local code
  code="$(curl -sS -m 15 -o "$resp_file" -w '%{http_code}' \
    -X POST -H "@${hdr_file}" --data-binary "@${body_file}" \
    "${CI_URL}/api/trigger")"
  if [ "$code" != "202" ]; then
    echo "::error::holywisp-ci /api/trigger returned HTTP ${code}: $(cat "$resp_file")"
    exit 1
  fi
  run_id="$(python3 -c 'import json,sys; d=json.load(open(sys.argv[1])); print(d.get("runId",""))' "$resp_file")"
  target_url="$(python3 -c 'import json,sys; d=json.load(open(sys.argv[1])); print(d.get("targetUrl",""))' "$resp_file")"
  echo "holywisp-ci: queued via /api/trigger runId=${run_id} url=${target_url}"
}

trigger_via_webhook() {
  local body_file="${tmp_dir}/hook_body.json"
  local hdr_file="${tmp_dir}/hook_headers.txt"
  local resp_file="${tmp_dir}/hook_resp.json"
  local gh_event="push"
  if [ "$EVENT" = "pull_request" ]; then
    gh_event="pull_request"
  fi

  REPO="$REPO" BRANCH="$BRANCH" SHA="$SHA" GH_EVENT="$gh_event" \
  PR_HEAD_REPO="${PR_HEAD_REPO:-$REPO}" \
  python3 - "$body_file" "$hdr_file" <<'PY'
import hashlib, hmac, json, os, sys
body_path, hdr_path = sys.argv[1], sys.argv[2]
gh_event = os.environ["GH_EVENT"]
repo = os.environ["REPO"]
branch = os.environ["BRANCH"]
sha = os.environ["SHA"]

if gh_event == "pull_request":
    payload = {
        "action": "synchronize",
        "repository": {"full_name": repo},
        "head": {
            "ref": branch,
            "sha": sha,
            "repo": {"full_name": os.environ.get("PR_HEAD_REPO", repo)},
        },
    }
else:
    payload = {
        "ref": f"refs/heads/{branch}",
        "after": sha,
        "repository": {"full_name": repo},
    }

body_bytes = json.dumps(payload, separators=(",", ":")).encode("utf-8")
with open(body_path, "wb") as f:
    f.write(body_bytes)

secret = os.environ["HW_CI_WEBHOOK_SECRET"].strip().encode("utf-8")
sig = hmac.new(secret, body_bytes, hashlib.sha256).hexdigest()
with open(hdr_path, "w", encoding="utf-8") as f:
    f.write(f"X-GitHub-Event: {gh_event}\n")
    f.write(f"X-Hub-Signature-256: sha256={sig}\n")
    f.write("Content-Type: application/json\n")
PY
  chmod 600 "$hdr_file"

  if [ "$DRY_RUN" = "1" ]; then
    echo "holywisp-ci: dry-run webhook event=${gh_event} payload=$(cat "$body_file")"
    return 0
  fi

  local code
  code="$(curl -sS -m 15 -o "$resp_file" -w '%{http_code}' \
    -X POST -H "@${hdr_file}" --data-binary "@${body_file}" \
    "${CI_URL}/webhook/github")"
  if [ "$code" != "202" ]; then
    echo "::error::holywisp-ci /webhook/github returned HTTP ${code}: $(cat "$resp_file")"
    exit 1
  fi
  run_id="$(python3 -c 'import json,sys; d=json.load(open(sys.argv[1])); print(d.get("runId",""))' "$resp_file")"
  target_url="$(python3 -c 'import json,sys; d=json.load(open(sys.argv[1])); print(d.get("targetUrl",""))' "$resp_file")"
  echo "holywisp-ci: queued via /webhook/github runId=${run_id} url=${target_url}"
}

find_existing_run() {
  local runs_file="${tmp_dir}/runs.json"
  local attempt
  for attempt in $(seq 1 12); do
    if curl -fsS -m 10 -o "$runs_file" "${CI_URL}/api/runs"; then
      run_id="$(REPO="$REPO" SHA="$SHA" python3 - "$runs_file" <<'PY'
import json, os, sys
data = json.load(open(sys.argv[1], encoding="utf-8"))
repo = os.environ["REPO"].lower()
sha = os.environ["SHA"].lower()
for r in data.get("runs", []):
    if r.get("repo", "").lower() == repo and r.get("sha", "").lower() == sha:
        if r.get("state") != "superseded":
            print(r.get("id", ""))
            break
PY
)"
      if [ -n "$run_id" ]; then
        target_url="${CI_URL}/runs/${run_id}"
        echo "holywisp-ci: tracking webhook runId=${run_id} url=${target_url}"
        return 0
      fi
    fi
    sleep 5
  done
  echo "::error::no holywisp-ci run found for ${REPO}@${SHA} after 60s (check repo webhook or configure HW_CI_WEBHOOK_SECRET)"
  exit 1
}

if [ -n "${HW_CI_API_TOKEN:-}" ] && [ "${#HW_CI_API_TOKEN}" -ge 16 ] && \
   { [ "$EVENT" = "workflow_dispatch" ] || [ -n "$STEPS" ]; }; then
  trigger_via_api
elif [ -n "${HW_CI_WEBHOOK_SECRET:-}" ] && [ "${#HW_CI_WEBHOOK_SECRET}" -ge 16 ]; then
  trigger_via_webhook
elif [ -n "${HW_CI_API_TOKEN:-}" ] && [ "${#HW_CI_API_TOKEN}" -ge 16 ]; then
  trigger_via_api
else
  echo "::notice::HW_CI_WEBHOOK_SECRET and HW_CI_API_TOKEN are not set; tracking the GitHub repo webhook run on ${CI_URL}"
  if [ "$DRY_RUN" = "1" ]; then
    echo "holywisp-ci: dry-run complete (webhook tracking mode)"
    exit 0
  fi
  find_existing_run
fi

if [ "$DRY_RUN" = "1" ]; then
  exit 0
fi

if [ -z "$run_id" ]; then
  echo "::error::holywisp-ci did not return a runId"
  exit 1
fi

deadline=$(( $(date +%s) + TIMEOUT_S ))
run_file="${tmp_dir}/run.json"
state="queued"

while true; do
  if curl -fsS -m 10 -o "$run_file" "${CI_URL}/api/runs/${run_id}"; then
    state="$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1])).get("state",""))' "$run_file")"
    case "$state" in
      success|failure|cancelled|superseded)
        break
        ;;
    esac
  fi
  if [ "$(date +%s)" -ge "$deadline" ]; then
    echo "::error::timed out after ${TIMEOUT_S}s waiting for holywisp-ci run ${run_id} (last state: ${state})"
    exit 1
  fi
  sleep "$POLL_S"
done

summary_file="${tmp_dir}/summary.md"
python3 - "$run_file" "$summary_file" <<'PY'
import json, sys
r = json.load(open(sys.argv[1], encoding="utf-8"))
lines = [
    f"### holywisp-ci run `{r.get('id', '')}`",
    f"- State: `{r.get('state', '')}` ({r.get('durationMs', 0)} ms)",
    f"- Repo: `{r.get('repo', '')}` @ `{r.get('sha', '')[:12]}` ({r.get('branch', '')})",
    f"- Report: {r.get('targetUrl') or r.get('url') or ''}",
]
if r.get("error"):
    lines.append(f"- Error: `{r['error']}`")
steps = r.get("steps") or []
if steps:
    lines.append("")
    lines.append("| Step | Status | Exit | Duration (ms) |")
    lines.append("| --- | --- | --- | --- |")
    for s in steps:
        lines.append(f"| `{s.get('name','')}` | `{s.get('status','')}` | `{s.get('exitCode',0)}` | {s.get('durationMs',0)} |")
targets = r.get("targets") or []
if targets:
    lines.append("")
    lines.append("| Cross target | Status | Exit | Duration (ms) |")
    lines.append("| --- | --- | --- | --- |")
    for t in targets:
        lines.append(f"| `{t.get('name','')}` | `{t.get('status','')}` | `{t.get('exitCode',0)}` | {t.get('durationMs',0)} |")
text = "\n".join(lines) + "\n"
print(text)
with open(sys.argv[2], "w", encoding="utf-8") as f:
    f.write(text)
PY

if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
  cat "$summary_file" >> "$GITHUB_STEP_SUMMARY"
fi

if [ "$state" != "success" ]; then
  echo "::group::holywisp-ci logs tail (${run_id})"
  curl -fsS -m 10 "${CI_URL}/api/runs/${run_id}/logs" | tail -n 120 || true
  echo "::endgroup::"
  echo "::error::holywisp-ci run ${run_id} ended with state=${state} (${target_url})"
  exit 1
fi
