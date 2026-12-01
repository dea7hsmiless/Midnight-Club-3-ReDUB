#!/usr/bin/env bash
# Release pre-flight: the checks that have actually failed on this project.
#   bash tools/release-check.sh
# Exit 0 = safe to build/tag/publish. Any FAIL line is a blocker.
set -uo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.." || exit 2

fail=0
note() { printf '%s\n' "$*"; }
ok()   { printf 'ok    %s\n' "$*"; }
bad()  { printf 'FAIL  %s\n' "$*"; fail=1; }
warn() { printf 'warn  %s\n' "$*"; }

# 1. One version for every game (CI: Tests -> Version and release notes)
if [ -f config/dub/app.env ] && [ -f config/remix/app.env ]; then
  # Strip CR: a Windows worktree keeps these files CRLF (core.autocrlf=true), and
  # `source` then folds the CR into the value, which breaks the greps below.
  ver=$(bash -c 'source config/dub/app.env; echo "$APP_VERSION"' | tr -d '\r')
  case "$ver" in
    [0-9]*.[0-9]*.[0-9]*) ok "config/dub APP_VERSION=$ver" ;;
    *) bad "config/dub APP_VERSION '$ver' is not x.y.z" ;;
  esac
  for cfg in config/*/app.env; do
    v=$(bash -c 'source "$1"; echo "$APP_VERSION"' _ "$cfg" | tr -d '\r')
    [ "$v" = "$ver" ] && ok "$cfg = $ver" || bad "$cfg = $v, expected $ver (one version for every game)"
  done
else
  warn "config/*/app.env not found; skipping version parity"
fi

# 2. Release notes section exists for that version
if [ -n "${ver:-}" ] && [ -f RELEASE_NOTES.md ]; then
  if grep -q "^## v$ver\b" RELEASE_NOTES.md; then
    ok "RELEASE_NOTES.md has '## v$ver'"
  else
    bad "RELEASE_NOTES.md has no '## v$ver' section (needed for the release body)"
  fi
fi

# 1b. Every platform's version is that same number.
# 0.2.6.1 shipped a Windows launcher reporting 0.2.6.0 and an iOS binary built
# with a hardcoded 0.2.5, both beside a game reporting 0.2.6.1. A version typed
# in twice is a version that drifts, so each hand-written copy is checked here.
if [ -n "${ver:-}" ]; then
  # Windows launcher: [assembly: AssemblyVersion("x.y.z")]
  lver=$(sed -n 's/^\[assembly: AssemblyVersion("\([^"]*\)")\].*/\1/p' .portable/Launcher.cs 2>/dev/null | head -1)
  if [ -n "$lver" ]; then
    [ "$lver" = "$ver" ] && ok ".portable/Launcher.cs AssemblyVersion=$ver" \
      || bad ".portable/Launcher.cs AssemblyVersion=$lver, expected $ver (edit the literal)"
  fi
  # iOS build script: no version may be pinned in it any more.
  if [ -f ios/build_ios.sh ]; then
    pinned=$(grep -n -- '-DMC3_VERSION=%s.*"[0-9]' ios/build_ios.sh 2>/dev/null | head -3)
    [ -z "$pinned" ] && ok "ios/build_ios.sh takes MC3_VERSION from app.env" \
      || { bad "ios/build_ios.sh pins a version instead of reading APP_VERSION:"; printf '%s\n' "$pinned"; }
  fi
  # Android app version is its own number, but it must parse and never regress
  # below the release: the APK and the release share a versionCode formula.
  aver=$(bash -c 'source config/remix/app.env; echo "$ANDROID_VERSION"' 2>/dev/null | tr -d '\r')
  if [ -n "$aver" ]; then
    code=$(( (${aver%%.*} * 10000 + $(echo "$aver" | cut -d. -f2) * 100 + $(echo "$aver" | cut -d. -f3)) * 1000 + 999 ))
    ok "config/remix ANDROID_VERSION=$aver (versionCode $code)"
  fi
fi

# 3. Mojibake in tracked text (the launcher and the release body both hit this)
mojibake=$(git grep -I -n -e 'â€' -e '├ó' -e 'Ã¢â' -e $'\uFFFD' -- . ':!tools/release-check.sh' 2>/dev/null | head -20)
if [ -n "$mojibake" ]; then
  bad "mojibake in tracked text:"
  printf '%s\n' "$mojibake"
else
  ok "no mojibake in tracked text"
fi

# 4. Launcher sources: UTF-8 BOM + compiler told it is UTF-8
for cs in .portable/Launcher.cs .portable/Xdvdfs.cs; do
  if [ -f "$cs" ]; then
    head3=$(head -c 3 "$cs" | od -An -tx1 | tr -d ' \n')
    [ "$head3" = "efbbbf" ] && ok "$cs has a UTF-8 BOM" \
      || bad "$cs lost its UTF-8 BOM (UTF-8 text will compile as ANSI)"
  fi
done
if [ -f .portable/Launcher.cs ]; then
  if grep -q -- '/codepage:65001' .portable/Build-Launcher.ps1 2>/dev/null; then
    ok "Build-Launcher.ps1 passes /codepage:65001"
  else
    bad "Build-Launcher.ps1 is missing /codepage:65001"
  fi
  if [ -f .portable/Xdvdfs.cs ]; then
    grep -q -- 'Xdvdfs.cs' .portable/Build-Launcher.ps1 2>/dev/null \
      && ok "Build-Launcher.ps1 compiles Xdvdfs.cs" \
      || bad "Build-Launcher.ps1 does not compile Xdvdfs.cs"
  fi
else
  warn "no .portable/Launcher.cs in this tree; skipping launcher checks"
fi

# 5. Working tree state (informational; a dirty tree cannot be tagged cleanly).
# MSYS2 Git reports CRLF-only differences that the Windows Git in this repo does not,
# so compare ignoring CR at EOL and look at untracked files separately.
real_changes=$(git diff --ignore-cr-at-eol --name-only 2>/dev/null)
untracked=$(git ls-files --others --exclude-standard 2>/dev/null)
if [ -n "$real_changes" ] || [ -n "$untracked" ]; then
  warn "working tree is dirty:"
  { printf '%s\n' "$real_changes"; printf '%s\n' "$untracked"; } | sed '/^$/d' | head -10
else
  ok "working tree clean (line-ending-only differences ignored)"
fi

# 6. Version already released? A published tag must not move.
if [ -n "${ver:-}" ] && git rev-parse -q --verify "refs/tags/v$ver" >/dev/null; then
  warn "tag v$ver already exists locally ($(git rev-parse --short "v$ver^{commit}")); never move a published tag — bump the version"
fi

# 7. Release packages: no player settings, no defaults that turn options on.
# 0.2.4a shipped dist/mcdub3remix_env.txt (MC3_PC_MUSIC=1), so every fresh
# extract started with PC music on. Check the finished artifacts, not dist:
# a local dist legitimately has the player's file.
shopt -s nullglob
packages=(release/*.zip release/*.tar.gz release/*.tgz)
shopt -u nullglob
if [ ${#packages[@]} -eq 0 ]; then
  warn "no release packages under release/ to audit; run tools/check-release-package.py on the artifact before upload"
else
  py="${MC3_PYTHON:-}"
  if [ -z "$py" ]; then
    for candidate in python3 python py; do
      if command -v "$candidate" >/dev/null 2>&1; then py=$candidate; break; fi
    done
  fi
  # MSYS2 has Python beside the compiler but not on the default PATH.
  if [ -z "$py" ] && [ -x /c/msys64/clang64/bin/python.exe ]; then
    py=/c/msys64/clang64/bin/python.exe
  fi
  if [ -z "$py" ]; then
    bad "no Python found to audit release packages (set MC3_PYTHON or install python3)"
  elif "$py" tools/check-release-package.py --version "${ver:-}" "${packages[@]}"; then
    ok "release packages carry no player settings, and name the right version"
  else
    bad "release package audit failed (see the FAIL lines above)"
  fi
fi

# 8. The two Android manifests stay in step.
# The no-music APK exists so Play Protect will install it; if the two manifests
# drift it could ship with the permission it was built to remove, so compare them.
if [ -f android/app/src/compat/AndroidManifest.xml ]; then
  if [ -z "${py:-}" ]; then
    for candidate in python3 python py; do
      if command -v "$candidate" >/dev/null 2>&1; then py=$candidate; break; fi
    done
  fi
  if [ -z "${py:-}" ]; then
    bad "no Python found to compare the Android manifests"
  elif "$py" tools/check_android_manifests.py; then
    ok "the compat manifest differs only by the two blocked declarations"
  else
    bad "android manifests drifted (see the FAIL lines above)"
  fi
else
  warn "no android/app/src/compat manifest; skipping the compat build check"
fi

# 9. Every required GL entry point exists in OpenGL ES, or is shimmed.
# 0.2.6 added glDrawBuffer (desktop GL) to the required table. nv2a_gl_load()
# treats one unresolved name as fatal, so Android and iOS showed a black screen
# and played audio, and every check here passed. This is the check that was
# missing; it fails on a new desktop-only name, or a shim that goes away.
if [ -z "${py:-}" ]; then
  for candidate in python3 python py; do
    if command -v "$candidate" >/dev/null 2>&1; then py=$candidate; break; fi
  done
fi
if [ -f xboxrecomp/src/nv2a_gl/gl_api.h ] && [ -f xboxrecomp/src/nv2a_gl/gl_api.c ]; then
  if [ -z "${py:-}" ]; then
    bad "no Python found to audit the GL entry points"
  elif "$py" tools/check_gl_es_entrypoints.py; then
    ok "every required GL entry point is in OpenGL ES or shimmed for it"
  else
    bad "a required GL entry point would be missing on Android and iOS (see above)"
  fi
else
  warn "no nv2a_gl sources; skipping the OpenGL ES entry-point check"
fi

# The AppImage must not bundle the sound stack or the GL stack: they have to
# match the host's drivers, and a stale copy inside the AppImage silenced
# audio on Ubuntu 26.04 (see the tool's docstring).
if [ -f tools/appimage/package.py ]; then
  if [ -z "${py:-}" ]; then
    bad "no Python found to audit the AppImage library policy"
  elif "$py" tools/check_appimage_libs.py; then
    ok "the AppImage leaves the sound and GL stacks to the host"
  else
    bad "the AppImage would bundle a library that must come from the host (see above)"
  fi
else
  warn "no tools/appimage/package.py; skipping the AppImage library check"
fi

# One key the schema rejects and RecompLauncher skips the whole file: no Easy
# Setup, no settings, and no save backups. It shipped that way twice.
if [ -f recomplauncher.json ]; then
  if [ -z "${py:-}" ]; then
    bad "no Python found to audit recomplauncher.json"
  elif "$py" tools/check_recomplauncher.py; then
    ok "every recomplauncher.json is valid and declares its saves"
  else
    bad "a recomplauncher.json would be refused by RecompLauncher (see above)"
  fi
else
  warn "no recomplauncher.json; skipping the RecompLauncher check"
fi

echo
if [ "$fail" -eq 0 ]; then
  note "release-check: PASS"
else
  note "release-check: FAIL"
fi
exit "$fail"
