#!/usr/bin/env python3
"""PC test of how text is read into the fonts' characters (src/ui/font.h): python tests/latin_host.py"""
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
out = os.path.join(ROOT, 'build', 'host')
os.makedirs(out, exist_ok=True)
exe = os.path.join(out, 'latin_host' + ('.exe' if os.name == 'nt' else ''))
subprocess.run(['gcc', '-std=c11', '-Wall', '-Wextra', '-Werror', '-I', os.path.join(ROOT, 'src'),
                os.path.join(ROOT, 'tests', 'latin_host.c'), '-o', exe], check=True)
sys.exit(subprocess.run([exe]).returncode)
