#!/bin/zsh
set -eu
export PATH="/opt/homebrew/bin:/usr/local/bin:$PATH"
exec python3 -B "${0:A:h}/run.py" check-key "$@"
