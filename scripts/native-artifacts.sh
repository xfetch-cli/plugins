#!/usr/bin/env bash
# Build and publish prebuilt native artifacts for an addon repository.
#
# Each addon repository owns a copy of this script and its workflow; the
# workflow checks out the repository at the run ref and passes its path as
# REPO_DIR. Every native addon advertises itself with an
# `xfetch-artifacts.json` sidecar (schema_version 1). This script:
#
#   plan      discover native addons and emit the build matrix
#   release   ensure one GitHub release per addon/version exists
#   build     build one addon on one runner or reuse an existing asset
#   finalize  write asset URLs + digests back into the sidecars on TARGET_BRANCH
#   verify    download every published asset and compare it with its sidecar
#
# Published assets are immutable: a version tag is built once, later runs reuse
# the existing asset instead of rebuilding or overwriting it, and the plan
# skips addons whose sidecar already pins every platform for the current
# version. Manual runs can set FORCE=1 (`repair: true` in the workflow) to
# re-download published assets and refresh their digests.
#
# Manifests are updated on TARGET_BRANCH. Protected branches such as main
# receive the sidecar changes through a pull request opened by the bot; dev
# keeps a direct push while validating the workflow.
set -uo pipefail
IFS=$'\n\t'

REPO_DIR="${REPO_DIR:?REPO_DIR is required}"
REPO_SLUG="${REPO_SLUG:?REPO_SLUG is required}"
TARGET_BRANCH="${TARGET_BRANCH:-main}"
FORCE="${FORCE:-0}"
BUILD_SHA="${BUILD_SHA:-$(git -C "$REPO_DIR" rev-parse HEAD)}"
ACTION="${1:?usage: native-artifacts.sh plan|release|build|finalize}"
TMP="${RUNNER_TEMP:-/tmp}/native-artifacts"
SHAS_DIR="${SHAS_DIR:-$TMP/shas}"
SUMMARY="${GITHUB_STEP_SUMMARY:-/dev/null}"
GITHUB_OUTPUT="${GITHUB_OUTPUT:-/dev/null}"

PLATFORMS_JSON='[
  {"os":"ubuntu-latest","triple":"x86_64-unknown-linux-gnu","ext":"","cargo_target":"","rust_targets":""},
  {"os":"ubuntu-24.04-arm","triple":"aarch64-unknown-linux-gnu","ext":"","cargo_target":"","rust_targets":""},
  {"os":"macos-15-intel","triple":"x86_64-apple-darwin","ext":"","cargo_target":"","rust_targets":""},
  {"os":"macos-15-intel","triple":"aarch64-apple-darwin","ext":"","cargo_target":"aarch64-apple-darwin","rust_targets":"aarch64-apple-darwin"},
  {"os":"windows-latest","triple":"x86_64-pc-windows-msvc","ext":".exe","cargo_target":"","rust_targets":""}
]'

error() { echo "::error::$*"; }
warn() { echo "::warning::$*"; }
note() { echo "$*"; }

sha256_file() {
    local line hash
    if command -v sha256sum >/dev/null 2>&1; then
        line="$(sha256sum "$1")"
    else
        line="$(shasum -a 256 "$1")"
    fi
    # MSYS/Git Bash prefixes the digest with a backslash for binary files.
    hash="$(printf '%s\n' "$line" \
        | sed -n 's/^[\\*]*\([0-9a-fA-F]\{64\}\).*/\1/p' \
        | head -n1 \
        | tr 'A-F' 'a-f')"
    if [ "${#hash}" -ne 64 ]; then
        error "failed to compute SHA-256 for $1"
        return 1
    fi
    printf '%s\n' "$hash"
}

# Prints a compact JSON array of native addons found in REPO_DIR.
discover() {
    PLATFORMS_JSON="$PLATFORMS_JSON" python3 - "$REPO_DIR" <<'PY'
import json
import os
import sys
import tomllib
from pathlib import Path

root = Path(sys.argv[1]).resolve()
platforms = json.loads(os.environ["PLATFORMS_JSON"])
addons = []
for sidecar in sorted(root.rglob("xfetch-artifacts.json")):
    if ".git" in sidecar.parts:
        continue
    directory = sidecar.parent
    try:
        document = json.loads(sidecar.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as err:
        raise SystemExit(f"{sidecar}: {err}") from err
    kind = document.get("kind")
    if kind not in ("plugin", "effect", "extension"):
        raise SystemExit(f"{sidecar}: unsupported kind {kind!r}")
    cargo_path = directory / "Cargo.toml"
    if not cargo_path.is_file():
        raise SystemExit(f"{sidecar}: missing Cargo.toml")
    package = tomllib.loads(cargo_path.read_text(encoding="utf-8"))["package"]
    name = package["name"]
    version = package["version"]
    prefix = f"xfetch-{kind}-"
    if name != f"{prefix}{directory.name}":
        raise SystemExit(
            f"{cargo_path}: package {name!r} does not match "
            f"'{prefix}{directory.name}'"
        )
    artifacts = document.get("artifacts", {})
    tag_fragment = f"/native-{directory.name}-v{version}/"
    published = all(
        isinstance(artifacts.get(platform["triple"]), dict)
        and tag_fragment in str(artifacts[platform["triple"]].get("url", ""))
        and len(str(artifacts[platform["triple"]].get("sha256", ""))) == 64
        for platform in platforms
    )
    addons.append(
        {
            "name": directory.name,
            "kind": kind,
            "version": version,
            "crate": name,
            "binary": name,
            "dir": str(directory.relative_to(root)),
            "sidecar": str(sidecar.relative_to(root)),
            "tag": f"native-{directory.name}-v{version}",
            "published": published,
        }
    )
addons.sort(key=lambda addon: addon["name"])
print(json.dumps(addons, separators=(",", ":")))
PY
}

plan() {
    local addons builds count
    addons="$(discover)" || { error "native addon discovery failed"; return 1; }
    if [ "$FORCE" != "1" ]; then
        addons="$(jq -c 'map(select(.published != true))' <<<"$addons")"
    fi
    count="$(jq 'length' <<<"$addons")"
    builds="$(jq -c --argjson platforms "$PLATFORMS_JSON" \
        '[.[] as $addon | $platforms[] |
          $addon + {
            "os": .os,
            "triple": .triple,
            "ext": .ext,
            "cargo_target": .cargo_target,
            "rust_targets": .rust_targets,
            "asset": ($addon.name + "-" + .triple)
          }]' <<<"$addons")"

    {
        echo "addons=$addons"
        echo "builds=$builds"
        if [ "$count" -gt 0 ]; then
            echo "has_addons=true"
        else
            echo "has_addons=false"
        fi
    } >> "$GITHUB_OUTPUT"

    note "Discovered $count native addon(s) needing publication; ${count} x 5 runner builds."
}

release() {
    local name="${ADDON_NAME:?ADDON_NAME is required}"
    local version="${ADDON_VERSION:?ADDON_VERSION is required}"
    local tag="${ADDON_TAG:?ADDON_TAG is required}"

    if gh release view "$tag" --repo "$REPO_SLUG" >/dev/null 2>&1; then
        note "Release $tag already exists."
        return 0
    fi
    note "Creating release $tag."
    if ! gh release create "$tag" --repo "$REPO_SLUG" --target "$BUILD_SHA" \
        --title "$name $version (native)" \
        --notes "Prebuilt native artifacts for $name $version."; then
        # Platform jobs run in parallel and may race to create the release.
        if gh release view "$tag" --repo "$REPO_SLUG" >/dev/null 2>&1; then
            note "Release $tag was created by another job."
            return 0
        fi
        error "failed to create release $tag"
        return 1
    fi
}

build() {
    local name="${ADDON_NAME:?ADDON_NAME is required}"
    local tag="${ADDON_TAG:?ADDON_TAG is required}"
    local crate="${CRATE:?CRATE is required}"
    local binary="${BINARY:?BINARY is required}"
    local triple="${TRIPLE:?TRIPLE is required}"
    local ext="${EXT:-}"
    local asset="${ASSET:?ASSET is required}"
    local target="${TARGET:-}"
    local binary_path sha asset_path asset_exists=0

    mkdir -p "$SHAS_DIR" "$TMP"
    if gh release view "$tag" --repo "$REPO_SLUG" --json assets --jq '.assets[].name' 2>/dev/null \
        | grep -qx "$asset"; then
        asset_exists=1
    fi

    asset_path="$TMP/$asset"
    if [ "$asset_exists" -eq 1 ]; then
        # Published assets are immutable. Reuse the existing bytes and only
        # refresh the sidecar digest so a re-run can repair drift without
        # rebuilding or overwriting the release.
        note "Reusing published $name for $triple from $tag."
        rm -f "$asset_path"
        if ! gh release download "$tag" --repo "$REPO_SLUG" \
            --pattern "$asset" --dir "$TMP" --clobber; then
            error "$name: failed to download existing asset $asset from $tag"
            return 1
        fi
    else
        if [ -n "$target" ]; then
            note "Building $name for $triple ($crate, cross target $target)."
            if ! (cd "$REPO_DIR" && cargo build --release --locked --target "$target" -p "$crate"); then
                error "$name: cargo build failed for $triple"
                return 1
            fi
            binary_path="$REPO_DIR/target/$target/release/${binary}${ext}"
        else
            note "Building $name for $triple ($crate)."
            if ! (cd "$REPO_DIR" && cargo build --release --locked -p "$crate"); then
                error "$name: cargo build failed for $triple"
                return 1
            fi
            binary_path="$REPO_DIR/target/release/${binary}${ext}"
        fi
        if [ ! -f "$binary_path" ]; then
            error "$name: built binary not found at $binary_path"
            return 1
        fi
        cp "$binary_path" "$asset_path"
    fi

    if ! sha="$(sha256_file "$asset_path")"; then
        error "$name: failed to hash $asset_path"
        return 1
    fi
    printf '%s  %s\n' "$sha" "$asset" > "$SHAS_DIR/${asset}.sha"

    if [ "$asset_exists" -eq 0 ]; then
        # Never clobber a published asset: a changed binary needs a new
        # version tag. If the upload races another job, fail instead of
        # silently replacing bytes.
        if ! gh release upload "$tag" "$asset_path" --repo "$REPO_SLUG"; then
            error "$name: failed to upload $asset to $tag"
            return 1
        fi
    fi
    note "$name $triple: $sha"
}

verify() {
    local sidecar triple url sha actual tmp failures=0 checked=0
    mkdir -p "$TMP"
    while IFS= read -r sidecar; do
        [ -n "$sidecar" ] || continue
        while IFS=$'\t' read -r triple url sha; do
            [ -n "$url" ] || continue
            checked=$((checked + 1))
            tmp="$TMP/verify-${checked}.bin"
            rm -f "$tmp"
            if ! curl -fsSL --retry 3 --max-time 300 "$url" -o "$tmp"; then
                error "failed to download $triple artifact for $sidecar: $url"
                failures=$((failures + 1))
                continue
            fi
            if ! actual="$(sha256_file "$tmp")"; then
                failures=$((failures + 1))
                rm -f "$tmp"
                continue
            fi
            rm -f "$tmp"
            if [ "$actual" != "$sha" ]; then
                error "SHA-256 mismatch for $sidecar ($triple): sidecar=$sha actual=$actual"
                failures=$((failures + 1))
            fi
        done < <(jq -r '.artifacts // {} | to_entries[] | [.key, .value.url, .value.sha256] | @tsv' "$sidecar")
    done < <(find "$REPO_DIR" -name 'xfetch-artifacts.json' -not -path '*/.git/*' | sort)

    note "Verified ${checked} artifact(s)."
    if [ "$failures" -ne 0 ]; then
        error "${failures} artifact verification failure(s)"
        return 1
    fi
}

finalize() {
    local addons changed
    addons="${ADDONS_JSON:?ADDONS_JSON is required}"
    if ! jq -e 'length > 0' <<<"$addons" >/dev/null; then
        note "No native addons; nothing to finalize."
        echo "updated=0" >> "$GITHUB_OUTPUT"
        return 0
    fi

    mkdir -p "$SHAS_DIR"
    {
        echo "## Native artifacts (${REPO_SLUG})"
        echo
        echo "| Addon | Version | Result |"
        echo "| --- | --- | --- |"
    } >> "$SUMMARY"

    # Prepare a bot branch based on the target branch. Protected branches
    # (main) receive the sidecar updates through a pull request; dev keeps the
    # direct push used while validating the workflow.
    local pr_branch="native-artifacts/sidecars"
    cd "$REPO_DIR" || {
        error "cannot enter $REPO_DIR"
        return 1
    }
    git config user.name "github-actions[bot]"
    git config user.email "41898282+github-actions[bot]@users.noreply.github.com"
    if ! git fetch origin "$TARGET_BRANCH"; then
        error "failed to fetch $TARGET_BRANCH"
        return 1
    fi
    if ! git checkout -B "$pr_branch" "origin/$TARGET_BRANCH"; then
        error "failed to check out $pr_branch from origin/$TARGET_BRANCH"
        return 1
    fi

    changed="$(ADDONS_JSON="$addons" PLATFORMS_JSON="$PLATFORMS_JSON" \
        SHAS_DIR="$SHAS_DIR" REPO_SLUG="$REPO_SLUG" REPO_DIR="$REPO_DIR" \
        SUMMARY="$SUMMARY" TARGET_BRANCH="$TARGET_BRANCH" python3 - <<'PY'
import json
import os
import sys
import tomllib
from pathlib import Path

repo = Path(os.environ["REPO_DIR"]).resolve()
shas = Path(os.environ["SHAS_DIR"])
summary = os.environ["SUMMARY"]
repo_slug = os.environ["REPO_SLUG"]
addons = json.loads(os.environ["ADDONS_JSON"])
platforms = json.loads(os.environ["PLATFORMS_JSON"])

changed = 0
missing = []
mismatched = 0

for addon in addons:
    addon_dir = repo / addon["dir"]
    sidecar = repo / addon["sidecar"]
    cargo_path = addon_dir / "Cargo.toml"
    if not cargo_path.is_file() or not sidecar.is_file():
        print(
            f"::error::{addon['sidecar']}: missing on {os.environ['TARGET_BRANCH']}",
            file=sys.stderr,
        )
        mismatched += 1
        continue
    package = tomllib.loads(cargo_path.read_text(encoding="utf-8"))["package"]
    if package["name"] != addon["crate"] or package["version"] != addon["version"]:
        print(
            f"::error::{addon['sidecar']}: target branch has "
            f"{package['name']}@{package['version']}, built "
            f"{addon['crate']}@{addon['version']}; refusing to update",
            file=sys.stderr,
        )
        mismatched += 1
        continue

    artifacts = {}
    for platform in platforms:
        asset = f"{addon['name']}-{platform['triple']}"
        sha_file = shas / f"{asset}.sha"
        if not sha_file.is_file():
            missing.append(asset)
            continue
        sha = sha_file.read_text(encoding="utf-8").split()[0].lstrip("\\*").lower()
        if len(sha) != 64 or any(ch not in "0123456789abcdef" for ch in sha):
            print(f"::error::invalid SHA-256 for {asset}", file=sys.stderr)
            missing.append(asset)
            continue
        artifacts[platform["triple"]] = {
            "url": (
                f"https://github.com/{repo_slug}/releases/download/"
                f"{addon['tag']}/{asset}"
            ),
            "sha256": sha,
        }

    current = json.loads(sidecar.read_text(encoding="utf-8"))
    version_tag = f"/native-{addon['name']}-v{addon['version']}/"
    preserved = {
        target: entry
        for target, entry in current.get("artifacts", {}).items()
        if isinstance(entry, dict) and version_tag in str(entry.get("url", ""))
    }
    preserved.update(artifacts)
    updated = {
        "schema_version": 1,
        "kind": current.get("kind", addon["kind"]),
        "artifacts": dict(sorted(preserved.items())),
    }
    if updated != current:
        sidecar.write_text(json.dumps(updated, indent=2) + "\n", encoding="utf-8")
        changed += 1

    result = "updated" if artifacts else "missing"
    if len(artifacts) < len(platforms):
        result = f"{len(artifacts)}/{len(platforms)} targets"
    with open(summary, "a", encoding="utf-8") as handle:
        handle.write(f"| {addon['name']} | {addon['version']} | {result} |\n")

for asset in missing:
    print(f"::warning::missing artifact {asset}")
print(f"changed={changed} missing={len(missing)} mismatched={mismatched}")
PY
)" || return 1

    note "Finalize: $changed"
    local updated_count
    updated_count="$(sed -n 's/^changed=\([0-9]*\).*/\1/p' <<<"$changed")"
    if [ "${updated_count:-0}" -gt 0 ]; then
        mapfile -t sidecars < <(jq -r '.[].sidecar' <<<"$addons")
        git add -- "${sidecars[@]}" 2>/dev/null || true
        if ! git diff --cached --quiet; then
            git commit -m "chore(native): publish prebuilt artifacts [native-artifacts]" || return 1

            if [ "$TARGET_BRANCH" = "main" ]; then
                if ! git push --force origin "HEAD:refs/heads/$pr_branch"; then
                    error "failed to push $pr_branch"
                    return 1
                fi
                local existing output attempt opened=0
                existing="$(gh pr list --repo "$REPO_SLUG" --base main --head "$pr_branch" \
                    --state open --json number --jq '.[0].number' 2>/dev/null || true)"
                if [ -n "$existing" ]; then
                    note "Updated existing sidecar PR #$existing."
                    printf 'Sidecar PR: #%s (updated)\n' "$existing" >> "$SUMMARY"
                else
                    for attempt in 1 2 3; do
                        if output="$(gh pr create --repo "$REPO_SLUG" --base main --head "$pr_branch" \
                            --title "chore(native): update prebuilt artifact sidecars" \
                            --body "Automated sidecar update from the Native artifacts workflow.

Merge this pull request to publish the prebuilt native artifacts on main." 2>&1)"; then
                            note "Opened sidecar PR: $output"
                            printf 'Sidecar PR: %s\n' "$output" >> "$SUMMARY"
                            opened=1
                            break
                        fi
                        note "PR creation attempt $attempt failed: $output"
                        existing="$(gh pr list --repo "$REPO_SLUG" --base main --head "$pr_branch" \
                            --state open --json number --jq '.[0].number' 2>/dev/null || true)"
                        if [ -n "$existing" ]; then
                            note "Using existing sidecar PR #$existing."
                            printf 'Sidecar PR: #%s\n' "$existing" >> "$SUMMARY"
                            opened=1
                            break
                        fi
                        if [ "$attempt" -lt 3 ]; then
                            note "Retrying PR creation in 10 seconds..."
                            sleep 10
                        fi
                    done
                    if [ "$opened" -ne 1 ]; then
                        error "failed to open the sidecar pull request after 3 attempts"
                        return 1
                    fi
                fi
            else
                if ! git push origin "HEAD:$TARGET_BRANCH"; then
                    error "failed to push $TARGET_BRANCH"
                    return 1
                fi
            fi
            echo "updated=1" >> "$GITHUB_OUTPUT"
            return 0
        fi
    fi
    echo "updated=0" >> "$GITHUB_OUTPUT"
}

case "$ACTION" in
    plan) plan ;;
    release) release ;;
    build) build ;;
    finalize) finalize ;;
    verify) verify ;;
    *)
        error "unknown action '$ACTION'"
        exit 2
        ;;
esac
