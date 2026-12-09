#!/bin/sh
# The crypto vectors against every available backend, plus the cross-backend checks.
#
#   sh tests/crypto/run.sh [--san] [backend...]
#
# Backends (default: all of them): awslc, awslc-noasm (AWS-LC without assembly), awslc-aead,
# openssl, libressl, boringssl, awslc-fips (opt-in: AWS-LC's FIPS build). A backend that isn't
# available here is reported as `skip` with the reason (scripts/crypto-build.sh --check); no
# backend is downloaded: fetch first with scripts/fetch-awslc.sh, scripts/crypto-build.sh
# libressl, boringssl or awslc-fips, or fetch-openssl-headers.
# wycheproof.ei and cross.ei read JSON with eider-json, the pinned release in .vendor/json
# (fetched on first use by scripts/vendor.sh); they are `skip` when it can't be fetched.
# --san: also run the RFC vectors with the glue and the program under ASan+UBSan.
#
# For each backend: rfc.ei (RFC 8439, 7748, 8032, 5869, 4231 and the package's misuse
# checks), cavp.ei (NIST CAVP), wycheproof.ei, pubkey.ei (RSA, P-384, keys from DER: openssl-made
# vectors, the key policy, negatives), kdf.ei (password hashing: PBKDF2 and scrypt, RFC 7914 and the
# parameters that are refused; a backend without scrypt skips its vectors) and openssl-diff.sh (the system openssl command signs and
# verifies in both directions). Then cross.ei: every pair of backends must
# give byte-identical results for each deterministic operation both provide, and each one
# verifies the others' fresh P-256 (random k) and Ed25519 signatures.
# awslc-fips runs the same programs, and none is skipped or fails for being in FIPS mode: the
# module refuses no algorithm, it records whether a call was an approved service. So after the
# vectors fips-indicator.c asks the module about each operation of the ABI and the `ok` line
# names those it does not count as approved (core/crypto/README.md "FIPS"); a status other
# than the recorded one is a FAIL.
# Output: `ok`, `FAIL` and `skip` lines; exit 1 on any failure.
cd "$(dirname "$0")/../.." || exit 1
EIDER_CACHE=off; export EIDER_CACHE
san=0
if [ "${1:-}" = --san ]; then san=1; shift; fi
want=${*:-awslc awslc-noasm awslc-aead openssl libressl boringssl awslc-fips}
out=target/crypto/test
mkdir -p "$out"
fail=0
have=
json=
for b in $want; do
  why=$(sh scripts/crypto-build.sh --check "$b" 2>&1) || { echo "skip crypto ($b): ${why#crypto-build: }"; continue; }
  # the backends whose build downloads a release: only when already built
  case $b in
    libressl) name=LibreSSL ;;
    boringssl) name=BoringSSL ;;
    awslc-fips) name=AWS-LC-FIPS ;;
    *) name= ;;
  esac
  if [ -n "$name" ] && [ ! -f "target/crypto/$b/libeider_crypto.a" ]; then
    echo "skip crypto ($b): not built (sh scripts/crypto-build.sh $b fetches $name and builds it)"; continue
  fi
  if ! sh scripts/crypto-build.sh "$b" > "$out/$b.build" 2>&1; then
    echo "FAIL crypto ($b): backend did not build ($out/$b.build)"; fail=1; continue
  fi
  if [ -z "$json" ]; then
    jwhy=$(sh scripts/vendor.sh fetch json 2>&1)
    case $? in
      0) json=yes ;;
      3) json=no; jwhy=$(printf '%s\n' "$jwhy" | grep 'cannot fetch' | head -1 | sed 's/^vendor.sh: //; s/, no source has it.*//') ;;
      *) echo "FAIL crypto: sh scripts/vendor.sh fetch json"; printf '%s\n' "$jwhy" | sed 's/^/  /'; exit 1 ;;
    esac
  fi
  have="$have $b"
  for t in rfc cavp wycheproof pubkey kdf; do
    if [ $t = wycheproof ] && [ $json = no ]; then echo "skip crypto wycheproof ($b): needs .vendor/json ($jwhy; sh scripts/vendor.sh fetch json)"; continue; fi
    start=$(date +%s)
    if scripts/ei-crypto --crypto "$b" run "tests/crypto/$t.ei" > "$out/$b.$t" 2>&1; then
      echo "ok   crypto $t ($b): $(tail -1 "$out/$b.$t" | sed 's/^[a-z]*: //') [$(($(date +%s) - start)) s]"
    else
      echo "FAIL crypto $t ($b): see $out/$b.$t"; grep FAIL "$out/$b.$t" | head -5; tail -2 "$out/$b.$t"; fail=1
    fi
  done
  # the differential half: the system openssl command signs and verifies against this backend
  sh tests/crypto/openssl-diff.sh "$b" > "$out/$b.diff" 2>&1; drc=$?
  cat "$out/$b.diff"
  [ $drc = 0 ] || fail=1
  if [ $json = no ]; then :
  elif scripts/ei-crypto --crypto "$b" run tests/crypto/cross.ei > "$out/$b.cross" 2>&1; then :; else
    echo "FAIL crypto cross emit ($b): see $out/$b.cross"; fail=1
  fi
  if [ "$b" = awslc-fips ]; then
    # what the module's service indicator says about each operation (fips-indicator.c)
    inc=$(ls -d target/crypto/awslc-fips-src/aws-lc-*/include 2>/dev/null | head -1)
    if ${CC:-cc} -std=c11 -O2 -pthread -I core -I core/crypto -I "$inc" -o "$out/fips-indicator" tests/crypto/fips-indicator.c \
         core/eider_core.c "target/crypto/$b/libeider_crypto.a" > "$out/$b.indicator" 2>&1 && "$out/fips-indicator" >> "$out/$b.indicator" 2>&1; then
      echo "ok   crypto fips-indicator ($b): $(tail -1 "$out/$b.indicator" | sed 's/^[a-z-]*: //'): $(sed -n 's/^not-approved  //p' "$out/$b.indicator" | tr '\n' ';' | sed 's/;$//; s/;/; /g')"
    else
      echo "FAIL crypto fips-indicator ($b): see $out/$b.indicator"; grep FAIL "$out/$b.indicator" | head -5; fail=1
    fi
  fi
  if [ $san = 1 ]; then
    for st in rfc pubkey; do
      if EIDER_CFLAGS="-fsanitize=address,undefined -fno-sanitize-recover=undefined" scripts/ei-crypto --san --crypto "$b" run tests/crypto/$st.ei > "$out/$b.san.$st" 2>&1; then
        echo "ok   crypto $st under ASan+UBSan ($b, glue and program instrumented)"
      else
        echo "FAIL crypto $st under ASan+UBSan ($b): see $out/$b.san.$st"; fail=1
      fi
    done
  fi
done

# every pair: identical deterministic outputs, and each verifies the other's signatures
if [ "$json" = no ] && [ -n "$have" ]; then
  echo "skip crypto cross: needs .vendor/json ($jwhy; sh scripts/vendor.sh fetch json)"; have=
fi
set -- $have
for a in "$@"; do
  for b in "$@"; do
    [ "$a" = "$b" ] && continue
    if [ "$a" \< "$b" ]; then
      r=$(awk '
        $1 == "p256sig" || $1 == "ed25519sig" || $1 == "p384sig" || $1 == "p256sha384sig" || $1 == "rsapsssig" { next }
        NR == FNR { v[$1] = $2; next }
        ($1 in v) { if (v[$1] == "unsupported" || $2 == "unsupported") { skip++ } else if (v[$1] == $2) { same++ } else { diff++; print "differs: " $1 > "/dev/stderr" } }
        END { printf "%d %d %d", same, diff, skip }' "$out/$a.cross" "$out/$b.cross" 2>"$out/$a-$b.diff")
      set -- $r
      if [ "$2" = 0 ] && [ "$1" -gt 0 ]; then
        echo "ok   crypto cross $a = $b: $1 deterministic outputs identical ($3 not compared: unsupported by one)"
      else
        echo "FAIL crypto cross $a vs $b: $2 differ ($out/$a-$b.diff)"; head -5 "$out/$a-$b.diff"; fail=1
      fi
      set -- $have
    fi
    if CRYPTO_CROSS=verify CRYPTO_CROSS_FILE="$out/$a.cross" scripts/ei-crypto --crypto "$b" run tests/crypto/cross.ei > "$out/$a-by-$b.verify" 2>&1; then
      echo "ok   crypto cross: $b verifies $a's signatures ($(tail -1 "$out/$a-by-$b.verify" | sed 's/^[a-z-]*: //'))"
    else
      echo "FAIL crypto cross: $b verifying $a's signatures ($out/$a-by-$b.verify)"; fail=1
    fi
  done
done
exit $fail
