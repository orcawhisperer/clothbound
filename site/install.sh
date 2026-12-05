#!/usr/bin/env bash
# Clothbound universal Linux installer (Arch / Omarchy & Flatpak distros).
#
#   curl -fsSL https://clothbound.app/install | bash
#
# Arch / Omarchy (pacman):
#   x86_64:  downloads the release package, verifies it against SHA256SUMS
#            (and its minisign/Ed25519 signature when available), and installs
#            it with pacman.
#   aarch64: downloads the tagged source archive, verifies it against
#            SHA256SUMS, and builds from source with makepkg.
#
# Ubuntu, Fedora, Debian, Mint, SteamOS, openSUSE, NixOS (flatpak):
#   x86_64:  downloads the verified .flatpak release bundle and installs it
#            for the current user with flatpak.
#
# Environment:
#   CLOTHBOUND_VERSION=0.5.2            install a specific release instead of the latest
#   CLOTHBOUND_METHOD=pacman|flatpak    force a specific install method
#   CLOTHBOUND_DRY_RUN=1                download and verify, but install nothing
#   CLOTHBOUND_MINISIGN_PUBKEY=...      override pinned minisign release signing public key
#   CLOTHBOUND_REQUIRE_SIGNATURE=1      require a valid SHA256SUMS signature (fail if absent)
#
# Everything is wrapped in main() so a partially downloaded script never runs.

_clothbound_work=""

main() {
  set -euo pipefail

  local repo="orcawhisperer/clothbound"
  local dry="${CLOTHBOUND_DRY_RUN:-0}"

  # Pinned minisign release signing public key (base64, generated via `minisign -G`).
  # Maintainer: set this constant to the repository's public key once MINISIGN_SECRET_KEY
  # is configured in GitHub Actions for v0.5.3+ signed releases.
  local default_minisign_pubkey=""
  local minisign_pubkey="${CLOTHBOUND_MINISIGN_PUBKEY:-$default_minisign_pubkey}"
  local require_sig="${CLOTHBOUND_REQUIRE_SIGNATURE:-0}"

  say()  { printf '\033[1m==>\033[0m %s\n' "$*"; }
  warn() { printf '\033[1;33mwarning:\033[0m %s\n' "$*" >&2; }
  die()  { printf '\033[1;31merror:\033[0m %s\n' "$*" >&2; exit 1; }
  need() { command -v "$1" >/dev/null 2>&1 || die "$1 is required but not installed."; }

  # Enforce HTTPS + TLS 1.2+ on every curl invocation (no plaintext HTTP downgrades).
  curl_https() {
    curl --proto '=https' --tlsv1.2 "$@"
  }

  run_interactive() {
    if [ -r /dev/tty ] && [ -w /dev/tty ]; then
      "$@" </dev/tty
    else
      "$@"
    fi
  }

  run_privileged() {
    if [ "$(id -u)" -eq 0 ]; then
      run_interactive "$@"
    elif command -v sudo >/dev/null 2>&1; then
      run_interactive sudo "$@"
    elif command -v doas >/dev/null 2>&1; then
      run_interactive doas "$@"
    else
      die "Root privileges are required to install packages (install sudo/doas or run as root)."
    fi
  }

  # Verify SHA256SUMS cryptographically using minisign when installed, or pure
  # OpenSSL Ed25519 (`openssl pkeyutl -verify`) as a zero-extra-package fallback.
  # Never ignores an invalid signature; only allows unsigned releases when the
  # release predates signing and CLOTHBOUND_REQUIRE_SIGNATURE != 1.
  verify_sha256sums_signature() {
    local base_url="$1"

    if [ -z "$minisign_pubkey" ]; then
      if [ "$require_sig" = 1 ]; then
        die "CLOTHBOUND_REQUIRE_SIGNATURE=1 requires a pinned CLOTHBOUND_MINISIGN_PUBKEY."
      fi
      return 0
    fi

    local have_minisig=0
    local have_raw_sig=0
    if curl_https -fsSL -o SHA256SUMS.minisig "$base_url/SHA256SUMS.minisig" 2>/dev/null; then
      have_minisig=1
    elif curl_https -fsSL -o SHA256SUMS.sig "$base_url/SHA256SUMS.sig" 2>/dev/null; then
      have_raw_sig=1
    fi

    if [ "$have_minisig" -eq 0 ] && [ "$have_raw_sig" -eq 0 ]; then
      if [ "$require_sig" = 1 ]; then
        die "Release v$version does not provide SHA256SUMS.minisig or SHA256SUMS.sig (CLOTHBOUND_REQUIRE_SIGNATURE=1)."
      fi
      warn "Release v$version does not include a SHA256SUMS signature yet; relying on HTTPS + SHA256SUMS."
      return 0
    fi

    say "Verifying SHA256SUMS cryptographic signature"

    # Primary path: native minisign verification.
    if [ "$have_minisig" -eq 1 ] && command -v minisign >/dev/null 2>&1; then
      minisign -Vm SHA256SUMS -x SHA256SUMS.minisig -P "$minisign_pubkey" >/dev/null ||
        die "minisign signature verification failed for SHA256SUMS!"
      return 0
    fi

    # Fallback path: pure OpenSSL Ed25519 verification against the pinned minisign public key.
    need openssl
    need base64
    need dd

    printf '%s' "$minisign_pubkey" | base64 -d > pub.minisign 2>/dev/null ||
      die "Pinned CLOTHBOUND_MINISIGN_PUBKEY is not valid base64."
    local pub_len
    pub_len=$(wc -c < pub.minisign | tr -d ' ')
    [ "$pub_len" -eq 42 ] || die "Invalid minisign public key length ($pub_len bytes; expected 42)."

    local pub_alg
    pub_alg=$(dd if=pub.minisign bs=1 count=2 2>/dev/null)
    [ "$pub_alg" = "Ed" ] || die "Unsupported minisign public key algorithm."

    dd if=pub.minisign bs=1 skip=2 count=8 of=pub.keyid 2>/dev/null
    # Wrap raw 32-byte Ed25519 public key in standard RFC 8410 SubjectPublicKeyInfo DER header.
    {
      printf '\x30\x2a\x30\x05\x06\x03\x2b\x65\x70\x03\x21\x00'
      dd if=pub.minisign bs=1 skip=10 count=32 2>/dev/null
    } > pub.der

    if [ "$have_minisig" -eq 1 ]; then
      local sig_line
      sig_line=$(awk 'NR == 2 { gsub(/\r$/, ""); print; exit }' SHA256SUMS.minisig)
      [ -n "$sig_line" ] || die "Malformed SHA256SUMS.minisig file."
      printf '%s' "$sig_line" | base64 -d > sig.bin 2>/dev/null ||
        die "Malformed base64 in SHA256SUMS.minisig."
      local sig_len
      sig_len=$(wc -c < sig.bin | tr -d ' ')
      [ "$sig_len" -eq 74 ] || die "Invalid minisig binary length ($sig_len bytes; expected 74)."

      dd if=sig.bin bs=1 skip=2 count=8 of=sig.keyid 2>/dev/null
      cmp -s pub.keyid sig.keyid || die "SHA256SUMS.minisig was signed by an unrecognized key ID!"

      dd if=sig.bin bs=1 skip=10 count=64 of=sig.raw 2>/dev/null
      local sig_alg
      sig_alg=$(dd if=sig.bin bs=1 count=2 2>/dev/null)
      case "$sig_alg" in
        ED)
          # Modern minisign prehashed mode: Ed25519 over BLAKE2b-512(message).
          openssl dgst -blake2b512 -binary -out sha256sums.b2 SHA256SUMS ||
            die "OpenSSL BLAKE2b-512 hashing failed."
          openssl pkeyutl -verify -pubin -keyform DER -inkey pub.der -rawin \
            -in sha256sums.b2 -sigfile sig.raw >/dev/null 2>&1 ||
            die "OpenSSL Ed25519 signature verification failed for SHA256SUMS!"
          ;;
        Ed)
          # Legacy minisign non-prehashed mode: PureEd25519 directly over message.
          openssl pkeyutl -verify -pubin -keyform DER -inkey pub.der -rawin \
            -in SHA256SUMS -sigfile sig.raw >/dev/null 2>&1 ||
            die "OpenSSL Ed25519 signature verification failed for SHA256SUMS!"
          ;;
        *)
          die "Unsupported minisign signature algorithm in SHA256SUMS.minisig."
          ;;
      esac
      return 0
    fi

    # Raw 64-byte Ed25519 signature fallback (`SHA256SUMS.sig`).
    local raw_len
    raw_len=$(wc -c < SHA256SUMS.sig | tr -d ' ')
    [ "$raw_len" -eq 64 ] || die "Invalid SHA256SUMS.sig length ($raw_len bytes; expected 64)."
    openssl dgst -blake2b512 -binary -out sha256sums.b2 SHA256SUMS >/dev/null 2>&1 || true
    if [ -s sha256sums.b2 ] && openssl pkeyutl -verify -pubin -keyform DER -inkey pub.der -rawin \
        -in sha256sums.b2 -sigfile SHA256SUMS.sig >/dev/null 2>&1; then
      return 0
    fi
    openssl pkeyutl -verify -pubin -keyform DER -inkey pub.der -rawin \
      -in SHA256SUMS -sigfile SHA256SUMS.sig >/dev/null 2>&1 ||
      die "OpenSSL Ed25519 signature verification failed for SHA256SUMS.sig!"
  }

  verify_sha256() {
    local file="$1"
    shift
    local expected=""
    local candidate
    for candidate in "$file" "$@"; do
      expected=$(awk -v f="$candidate" 'NF >= 2 && ($2 == f || $2 == ("*" f)) { print $1; exit }' SHA256SUMS)
      [ -n "$expected" ] && break
    done
    [ -n "$expected" ] || die "No SHA256SUMS entry found for $file."
    printf '%s  %s\n' "$expected" "$file" | sha256sum -c - >/dev/null || die "Checksum mismatch for $file."
  }

  resolve_arch_pkg_filename() {
    local ver="$1"
    local parsed
    parsed=$(awk -v p="clothbound-${ver}-" -v s="-x86_64.pkg.tar.zst" '
      NF >= 2 {
        f = $2;
        sub(/^\*/, "", f);
        if (index(f, p) == 1 && length(f) > length(p) + length(s) &&
            substr(f, length(f) - length(s) + 1) == s && f !~ /\//) {
          print f;
          exit;
        }
      }' SHA256SUMS)
    local pkg_re='^clothbound-[0-9A-Za-z._+-]+-x86_64\.pkg\.tar\.zst$'
    if [ -n "$parsed" ] && [[ "$parsed" =~ $pkg_re ]]; then
      printf '%s\n' "$parsed"
    else
      printf 'clothbound-%s-1-x86_64.pkg.tar.zst\n' "$ver"
    fi
  }

  local method="${CLOTHBOUND_METHOD:-}"
  if [ -z "$method" ]; then
    if command -v pacman >/dev/null 2>&1; then
      method="pacman"
    elif command -v flatpak >/dev/null 2>&1; then
      method="flatpak"
    else
      die "Neither pacman nor flatpak was found. Install Flatpak (https://flatpak.org/setup/) or build from source: https://github.com/$repo"
    fi
  fi

  case "$method" in
    pacman)  need pacman ;;
    flatpak) need flatpak ;;
    *)       die "Unsupported CLOTHBOUND_METHOD: $method (expected pacman or flatpak)." ;;
  esac

  need curl
  need sha256sum
  need awk

  local version="${CLOTHBOUND_VERSION:-}"
  if [ -z "$version" ]; then
    # Resolve the latest release tag via GitHub's /releases/latest HTTP redirect
    # instead of api.github.com (avoids 60 req/hr unauthenticated IP rate limits).
    local latest_url
    latest_url=$(curl_https -fsSLI --max-redirs 5 -o /dev/null -w '%{url_effective}' "https://github.com/$repo/releases/latest") ||
      die "Could not find the latest release. Set CLOTHBOUND_VERSION and retry."
    case "$latest_url" in
      */releases/tag/*)
        version="${latest_url##*/releases/tag/}"
        version="${version%%[?#]*}"
        ;;
      *)
        die "Could not determine latest release tag from $latest_url. Set CLOTHBOUND_VERSION and retry."
        ;;
    esac
    [ -n "$version" ] || die "Could not find the latest release. Set CLOTHBOUND_VERSION and retry."
  fi
  local version_re='^v?[0-9]+\.[0-9]+\.[0-9]+([-.][A-Za-z0-9.]+)?$'
  [[ "$version" =~ $version_re ]] || die "Invalid version format: $version"
  version="${version#v}"

  local arch
  arch="${CLOTHBOUND_ARCH:-$(uname -m)}"
  _clothbound_work=$(mktemp -d)
  trap '[ -n "${_clothbound_work:-}" ] && rm -rf -- "$_clothbound_work"' EXIT
  cd "$_clothbound_work"

  local base="https://github.com/$repo/releases/download/v$version"

  curl_https -fsSL -o SHA256SUMS "$base/SHA256SUMS" ||
    die "Could not download SHA256SUMS for Clothbound $version."
  verify_sha256sums_signature "$base"

  if [ "$method" = "flatpak" ]; then
    case "$arch" in
      x86_64)
        local bundle="clothbound-$version-x86_64.flatpak"
        say "Downloading Clothbound $version Flatpak bundle for x86_64"
        curl_https -fL --progress-bar -o "$bundle" "$base/$bundle" ||
          die "Clothbound $version does not include a prebuilt x86_64 Flatpak bundle yet. See https://github.com/$repo/tree/master/flatpak to build locally."
        say "Verifying checksum"
        verify_sha256 "$bundle"
        if [ "$dry" = 1 ]; then say "Dry run: would install org.kde.Platform//6.10 and ./$bundle via flatpak --user"; return; fi
        say "Ensuring Flathub user remote and Qt 6.10 runtime are ready"
        flatpak remote-add --if-not-exists --user flathub https://dl.flathub.org/repo/flathub.flatpakrepo
        flatpak remote-modify --user --enable flathub >/dev/null 2>&1 || true
        flatpak install --user -y --noninteractive flathub org.kde.Platform//6.10
        if printf '%s' "${XDG_CURRENT_DESKTOP:-}" | grep -qi gnome; then
          flatpak install --user -y --noninteractive flathub org.kde.WaylandDecoration.QAdwaitaDecorations//6.10 >/dev/null 2>&1 || true
        fi
        say "Installing Clothbound $version via Flatpak"
        flatpak install --user -y --noninteractive "./$bundle"
        say "Clothbound $version is installed. Open it from your app launcher, or run: flatpak run app.clothbound.Reader"
        return
        ;;
      aarch64)
        die "No prebuilt aarch64 Flatpak bundle yet. Build locally with flatpak-builder: https://github.com/$repo/tree/master/flatpak"
        ;;
      *)
        die "Unsupported architecture: $arch (x86_64 and aarch64 are supported)."
        ;;
    esac
  fi

  need tar
  case "$arch" in
    x86_64)
      local pkg
      pkg=$(resolve_arch_pkg_filename "$version")
      say "Downloading Clothbound $version ($pkg)"
      curl_https -fL --progress-bar -o "$pkg" "$base/$pkg" || die "Clothbound $version has no x86_64 package ($pkg) on GitHub Releases."
      say "Verifying checksum"
      verify_sha256 "$pkg"
      if [ "$dry" = 1 ]; then say "Dry run: would run pacman -U --needed $pkg"; return; fi
      say "Installing (pacman may ask for your password)"
      run_privileged pacman -U --needed "./$pkg"
      ;;
    aarch64)
      [ "$(id -u)" -ne 0 ] || die "Run this installer as a normal user (makepkg cannot run as root)."
      local src="clothbound-$version.tar.gz"
      say "No prebuilt aarch64 package yet; building Clothbound $version from source"
      curl_https -fL --progress-bar -o "$src" "https://github.com/$repo/archive/refs/tags/v$version.tar.gz" || die "Clothbound $version was not found on GitHub."
      say "Verifying checksum"
      verify_sha256 "$src" "v$version.tar.gz" "src.tar.gz"
      tar -xzf "$src"
      cd "clothbound-$version/pkgbuild"
      if [ "$dry" = 1 ]; then say "Dry run: would run makepkg -si in $PWD"; return; fi
      if ! pacman -Qg base-devel >/dev/null 2>&1; then
        say "Installing build tools (pacman may ask for your password)"
        run_privileged pacman -S --needed base-devel
      fi
      say "Building (this takes a few minutes)"
      run_interactive makepkg -si --needed
      ;;
    *)
      die "Unsupported architecture: $arch (x86_64 and aarch64 are supported)."
      ;;
  esac

  say "Clothbound $version is installed. Open it from the app launcher, or run: clothbound"
}

main "$@"
