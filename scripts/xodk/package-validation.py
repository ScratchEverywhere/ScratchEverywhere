#!/usr/bin/env python3
"""Compatibility entry point for the portable production distribution packager."""
import pathlib,subprocess,sys
subprocess.run([sys.executable,str(pathlib.Path(__file__).resolve().parents[1]/'ci/package-console.py'),'--platform','xbox',*sys.argv[1:]],check=True)
