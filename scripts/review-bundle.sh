#!/usr/bin/env bash
# Collects everything needed for a review into one file: /tmp/review.md
cd "$(git rev-parse --show-toplevel)"
git fetch origin
{
  echo "# Review bundle"
  echo "Branch: $(git branch --show-current)"
  echo; echo "## git status"; git status --short
  echo; echo "## Changed files vs origin/main"; git diff origin/main --stat
  echo; echo "## Review request"
  cat vault/reviews/*.md 2>/dev/null || echo "(none found)"
  echo; echo "## Diff"; git diff origin/main
} > /tmp/review.md
wc -c /tmp/review.md
