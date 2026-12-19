#!/usr/bin/env sh

set -eu

REPO="sammwyy/clay"
ASSET="clay-linux-x86_64"
INSTALL_DIR="${HOME}/.local/bin"
INSTALL_PATH="${INSTALL_DIR}/clay"
LATEST_URL="https://github.com/${REPO}/releases/latest"

command -v curl >/dev/null 2>&1 || {
    echo "curl is required to install Clay." >&2
    exit 1
}

command -v gh >/dev/null 2>&1 || {
    echo "GitHub CLI (gh) is required to verify Clay release provenance." >&2
    exit 1
}

latest_url="$(curl -fsSL -o /dev/null -w '%{url_effective}' "${LATEST_URL}")"
version="${latest_url##*/}"

if [ "${latest_url}" != "https://github.com/${REPO}/releases/tag/${version}" ] ||
    ! printf '%s\n' "${version}" | LC_ALL=C grep -Eq '^v[0-9]+\.[0-9]+\.[0-9]+([-+][A-Za-z0-9.+-]+)?$'; then
    echo "Could not determine the latest Clay release." >&2
    exit 1
fi

download_url="https://github.com/${REPO}/releases/download/${version}/${ASSET}"
temporary_dir="$(mktemp -d "${TMPDIR:-/tmp}/clay.XXXXXX")"
trap 'rm -rf -- "${temporary_dir}"' EXIT
trap 'exit 1' HUP INT TERM
binary="${temporary_dir}/${ASSET}"
bundle="${binary}.sigstore.json"

echo "Downloading latest release (${version})..."
curl -fL --retry 3 --retry-delay 1 -o "${binary}" "${download_url}"
curl -fL --retry 3 --retry-delay 1 -o "${bundle}" "${download_url}.sigstore.json"

# A single subject binds the name to the digest verified by gh.
if ! verified="$(gh attestation verify "${binary}" --bundle "${bundle}" \
    --hostname github.com --repo "${REPO}" --source-ref "refs/tags/${version}" \
    --cert-identity "https://github.com/${REPO}/.github/workflows/release.yml@refs/tags/${version}" \
    --deny-self-hosted-runners --format json \
    --jq 'any(.[]; .verificationResult.statement.subject | length == 1 and .[0].name == "'"${ASSET}"'")')" ||
    [ "${verified}" != true ]; then
    echo "Could not verify Clay release provenance; nothing was installed." >&2
    exit 1
fi

mkdir -p "${INSTALL_DIR}"
install -m 0755 "${binary}" "${INSTALL_PATH}"

echo "Installed under ${INSTALL_PATH}"
case ":${PATH:-}:" in
    *":${INSTALL_DIR}:"*) ;;
    *) echo "For the current shell: export PATH=\"${INSTALL_DIR}:\$PATH\"" ;;
esac
