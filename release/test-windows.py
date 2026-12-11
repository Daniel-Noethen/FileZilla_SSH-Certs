"""Verify the packaged Windows executable can load its runtime dependencies."""
from pathlib import Path
import subprocess
import sys

binary = Path(sys.argv[1]).resolve()
result = subprocess.run([binary, '--version'], capture_output=True, text=True, timeout=30)
print(result.stdout)
print(result.stderr)
if result.returncode or '3.72.1' not in result.stdout + result.stderr:
    raise SystemExit('The packaged Windows executable failed its version check')
