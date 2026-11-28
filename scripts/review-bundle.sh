#!/usr/bin/env bash
# Collects everything needed for a review into one file: /tmp/review.md
cd "$(git rev-parse --show-toplevel)"
{
  echo "# Review bundle"
  echo "Branch: $(git branch --show-current)"
  echo; echo "## git status"; git status --short
  echo; echo "## Changed files vs main"; git diff main --stat
  echo; echo "## Review request"
  cat vault/reviews/*.md 2>/dev/null || echo "(none found)"
  echo; echo "## Diff"; git diff main
} > /tmp/review.md
wc -c /tmp/review.md
