"""Exercise the installers with genuine GitHub CLI fixtures, without a release.

Pass a directory containing the two files from cli/cli's attestation fixture
and a trusted_root.jsonl captured independently with gh attestation trusted-root.
"""

import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = Path(sys.argv[1]).resolve()
SIGNED_NAME = "github_provenance_demo-0.0.12-py3-none-any.whl"
BUNDLE = "github_provenance_demo-0.0.12-py3-none-any-bundle.jsonl"
WINDOWS = sys.platform == "win32"


def configure(path, script, version, sandbox):
    # Substitute only policy constants for the upstream public fixture. Keep the
    # verifier, bundle/digest check, name policy and install operations real.
    script = (script.replace("sammwyy/clay", "actions/attest-demo")
              .replace(".github/workflows/release.yml", ".github/workflows/build-python.yml")
              .replace("refs/tags/$version", "refs/heads/" + version)
              .replace("refs/tags/${version}", "refs/heads/" + version))
    if WINDOWS:
        script = script.replace(
            "'--hostname', 'github.com'", "'--custom-trusted-root', $env:CLAY_TEST_ROOT, '--hostname', 'github.com'"
        )
        (sandbox / "installer.ps1").write_text(script, encoding="utf-8")
        path.write_text(r"""
$oldPath = $env:Path
$oldMachinePath = [Environment]::GetEnvironmentVariable('Path', 'Machine')
try {
    function Invoke-RestMethod { @{ tag_name = 'v1.0.0' } }
    function Invoke-WebRequest($Uri, $Headers, $OutFile, [switch]$UseBasicParsing) {
        if ($Uri.EndsWith('.sigstore.json')) {
            Copy-Item -LiteralPath $env:CLAY_TEST_BUNDLE -Destination $OutFile -ErrorAction Stop
        } else {
            Copy-Item -LiteralPath $env:CLAY_TEST_BINARY -Destination $OutFile -ErrorAction Stop
        }
    }
    $failed = $false
    try { & "$PSScriptRoot/installer.ps1" -AllUsers } catch { $failed = $true; Write-Host $_ }
    if ($failed) {
        if ($oldPath -cne $env:Path -or $oldMachinePath -cne [Environment]::GetEnvironmentVariable('Path', 'Machine')) {
            throw 'PATH changed on rejected install'
        }
        exit 10
    }
    $dest = Join-Path $env:ProgramFiles 'Clay'
    if (($env:Path -split ';') -notcontains $dest -or
        (([Environment]::GetEnvironmentVariable('Path', 'Machine') -split ';') -notcontains $dest)) {
        throw 'PATH not updated on successful install'
    }
} finally {
    if ($oldMachinePath -cne [Environment]::GetEnvironmentVariable('Path', 'Machine')) {
        [Environment]::SetEnvironmentVariable('Path', $oldMachinePath, 'Machine')
    }
}
""", encoding="utf-8")
    else:
        script = script.replace('--hostname github.com', '--custom-trusted-root "$CLAY_TEST_ROOT" --hostname github.com')
        path.write_text(script, encoding="utf-8")
        curl = sandbox / "curl"
        curl.write_text('''#!/bin/sh
for arg do url=$arg; done
case "$url" in
  */releases/latest) printf '%s' 'https://github.com/actions/attest-demo/releases/tag/v1.0.0' ;;
  *)
    while [ "$1" != -o ]; do shift; done
    case "$url" in
      *.sigstore.json) cp "$CLAY_TEST_BUNDLE" "$2" ;;
      *) cp "$CLAY_TEST_BINARY" "$2" ;;
    esac ;;
esac
''', encoding="utf-8")
        curl.chmod(0o755)


def run_case(case):
    with tempfile.TemporaryDirectory(prefix="clay installer ") as tmp:
        sandbox = Path(tmp)
        env = dict(os.environ, CLAY_TEST_ROOT=str(FIXTURE / "trusted_root.jsonl"))
        asset = "clay-win-x86_64.exe" if WINDOWS else "clay-linux-x86_64"
        original = ROOT / ("install.ps1" if WINDOWS else "install.sh")
        script = original.read_text(encoding="utf-8")
        if case != "wrong-asset":
            script = script.replace(asset, SIGNED_NAME)
        binary = (FIXTURE / SIGNED_NAME).read_bytes()
        bin_input = sandbox / "binary"
        bin_input.write_bytes(binary + b"tampered" if case == "tampered" else binary)
        proof_input = sandbox / "bundle"
        if case != "missing":
            proof = (FIXTURE / BUNDLE).read_text(encoding="utf-8")
            if case == "invalid-signature":
                data = json.loads(proof)
                sig = data["dsseEnvelope"]["signatures"][0]
                sig["sig"] = ("A" if sig["sig"][0] != "A" else "B") + sig["sig"][1:]
                proof = json.dumps(data)
            proof_input.write_text(proof, encoding="utf-8")
        env.update(CLAY_TEST_BINARY=str(bin_input), CLAY_TEST_BUNDLE=str(proof_input))
        runner = sandbox / ("run.ps1" if WINDOWS else "run.sh")
        configure(runner, script, "other" if case == "wrong-version" else "main", sandbox)
        if WINDOWS:
            env["PROGRAMFILES"] = str(sandbox)
            dest = sandbox / "Clay" / "clay.exe"
            command = ["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(runner)]
            rejected = 10
        else:
            env.update(HOME=str(sandbox), TMPDIR=str(sandbox), PATH=f"{sandbox}:{env['PATH']}")
            dest = sandbox / ".local" / "bin" / "clay"
            command = ["sh", str(runner)]
            rejected = 1
        dest.parent.mkdir(parents=True)
        dest.write_bytes(b"old Clay")
        result = subprocess.run(command, env=env, text=True, capture_output=True, timeout=60, check=False)
        assert result.returncode == (0 if case == "valid" else rejected), (case, result)
        assert dest.read_bytes() == (binary if case == "valid" else b"old Clay"), case
        if not WINDOWS:
            assert ("export PATH=" in result.stdout) == (case == "valid"), (case, result.stdout)
            assert not list(sandbox.glob("clay.*")), case
        print(f"Installer: {case} passed")


for scenario in ("valid", "missing", "tampered", "invalid-signature", "wrong-version", "wrong-asset"):
    run_case(scenario)
