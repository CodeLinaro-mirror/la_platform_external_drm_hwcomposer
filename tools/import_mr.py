#!/usr/bin/env python3

import argparse
import json
import os
import subprocess
import sys
from typing import Dict, List
import urllib.request

PROJECT_PATH = "drm-hwcomposer%2Fdrm-hwcomposer"
GITLAB_API_BASE = (
    f"https://gitlab.freedesktop.org/api/v4/projects/{PROJECT_PATH}"
)
UPSTREAM_URL = (
    "https://gitlab.freedesktop.org/drm-hwcomposer/drm-hwcomposer.git"
)

VERBOSE = False


def verbose_print(msg: str):
  if VERBOSE:
    print(f"DEBUG: {msg}")


def run_command(cmd: List[str], cwd=None, capture_output=True):
  verbose_print(f"Running: {' '.join(cmd)}")
  result = subprocess.run(
      cmd, cwd=cwd, capture_output=capture_output, text=True
  )
  if VERBOSE and result.stdout:
    verbose_print(f"Stdout: {result.stdout.strip()}")
  if VERBOSE and result.stderr:
    verbose_print(f"Stderr: {result.stderr.strip()}")
  return result


def get_mr_info(mr_number: int) -> Dict:
  url = f"{GITLAB_API_BASE}/merge_requests/{mr_number}"
  verbose_print(f"Fetching MR info from: {url}")
  with urllib.request.urlopen(url) as response:
    return json.loads(response.read().decode())


def get_mr_commits(mr_number: int) -> List[Dict]:
  url = f"{GITLAB_API_BASE}/merge_requests/{mr_number}/commits"
  verbose_print(f"Fetching MR commits from: {url}")
  with urllib.request.urlopen(url) as response:
    return json.loads(response.read().decode())


def has_conflict_markers(cwd: str) -> bool:
  # Check for conflict markers in the working tree
  res = run_command(
      ["git", "grep", "-lE", "^(<<<<<<<|=======|>>>>>>>)"], cwd=cwd
  )
  return res.returncode == 0


def wait_for_resolution(cwd: str):
  print("\nMerge conflict detected!")
  print("Please resolve the conflict in another terminal or IDE.")
  print(
      "Once resolved, 'git add' the changes but DO NOT 'git cherry-pick"
      " --continue'."
  )

  if not sys.stdin.isatty():
    print(
        "Error: Non-interactive mode detected during merge conflict. Resolve"
        " manually and restart."
    )
    sys.exit(1)

  while True:
    input(
        "Press Enter once you have resolved the conflicts and added the"
        " files..."
    )

    if has_conflict_markers(cwd):
      print("Error: Conflict markers still detected in the following files:")
      run_command(
          ["git", "grep", "-lE", "^(<<<<<<<|=======|>>>>>>>)"],
          cwd=cwd,
          capture_output=False,
      )
      continue

    status = run_command(["git", "status", "--porcelain"], cwd=cwd)
    # Unmerged paths start with 'U'
    if any(line.startswith("U") for line in status.stdout.splitlines()):
      print("Error: Some files are still unmerged. Did you 'git add' them?")
      continue

    break


def main():
  global VERBOSE
  parser = argparse.ArgumentParser(
      description="Import a GitLab MR into drm_hwcomposer"
  )
  parser.add_argument("mr_number", type=int, help="Merge Request number")
  parser.add_argument(
      "-v", "--verbose", action="store_true", help="Enable verbose logging"
  )
  args = parser.parse_args()

  VERBOSE = args.verbose
  repo_root = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))

  try:
    mr_info = get_mr_info(args.mr_number)
  except Exception as e:
    print(f"Error fetching MR info: {e}")
    sys.exit(1)

  is_merged = mr_info.get("state") == "merged"
  mr_url = mr_info.get("web_url")

  print(f"MR {args.mr_number}: {mr_info.get('title')}")
  print(f"Status: {mr_info.get('state')}")

  commits = get_mr_commits(args.mr_number)
  # GitLab returns commits newest first, we want to apply them oldest first.
  commits.reverse()

  # Ensure we have the latest commits from the MR.
  # Use the merge request special ref to get the head of the MR directly from the URL.
  print(f"Fetching MR head from {UPSTREAM_URL}...")
  run_command(
      [
          "git",
          "fetch",
          UPSTREAM_URL,
          f"refs/merge-requests/{args.mr_number}/head",
      ],
      cwd=repo_root,
  )

  for commit in commits:
    sha = commit["id"]
    short_sha = sha[:12]
    print(f"\nApplying commit {short_sha}: {commit['title']}")

    # Verify if commit exists
    check_res = run_command(["git", "cat-file", "-e", sha], cwd=repo_root)
    if check_res.returncode != 0:
      print(f"Error: Commit {sha} not found locally even after fetch.")
      sys.exit(1)

    # Try to cherry-pick normally
    res = run_command(["git", "cherry-pick", "-x", sha], cwd=repo_root)

    was_backported = False
    if res.returncode != 0:
      was_backported = True
      wait_for_resolution(repo_root)
      # After resolution, continue cherry-pick to create the commit
      run_command(
          ["git", "cherry-pick", "--continue", "--no-edit"], cwd=repo_root
      )

    # Now the commit is created. Amend it to add prefix and link.
    msg_res = run_command(["git", "log", "-1", "--pretty=%B"], cwd=repo_root)
    current_msg = msg_res.stdout.strip()

    # Prompt for Bug ID interactively
    print(f"\n==================================================")
    print(f"Commit Subject: {commit['title']}")
    print(f"MR ID: {args.mr_number}")

    # If not interactive, try reading from /dev/tty
    if not sys.stdin.isatty():
        try:
            with open("/dev/tty", "r") as tty_in:
                print("Enter Bug ID for this commit (or leave empty to skip bug trailer): ", end="", flush=True, file=sys.stderr)
                bug_id = tty_in.readline().strip()
        except OSError:
            bug_id = ""
    else:
        bug_id = input("Enter Bug ID for this commit (or leave empty to skip bug trailer): ").strip()

    prefix = "UPSTREAM: " if is_merged else "FROMGIT: "
    if was_backported:
      prefix = "BACKPORT: " + prefix

    new_msg = f"{prefix}{current_msg}\n\n"
    if bug_id:
        new_msg += f"Bug: {bug_id}\n"
    new_msg += f"Test: TreeHugger\n"
    if mr_url:
        new_msg += f"Merged-In: {mr_url}\n"

    # Final commit amendment
    verbose_print("Amending commit message...")
    run_command(["git", "commit", "--amend", "-m", new_msg], cwd=repo_root)
    print(f"Successfully applied with prefix: {prefix.strip()}")


if __name__ == "__main__":
  main()
