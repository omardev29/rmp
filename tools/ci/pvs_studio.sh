#!/usr/bin/env bash
# What .github/workflows/pvs-studio.yml runs, the framework's alone: PVS-Studio over our C++, and its
# report as SARIF for GitHub's code scanning.
#
#   rmp ci pvs_studio    in the build image, with PVS_STUDIO_CREDENTIALS in the environment
#
# The analyzer is proprietary, so it cannot be in the image, which is public: it is downloaded here, the
# one version thirdparty/FROZEN_VERSIONS.md pins, by its sha256, and unpacked under build/. Nothing of it
# is kept. The licence is the free one for open source. It is a name and a key, and the secret is both,
# with a space between them.

set -euo pipefail
cd "$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
# shellcheck source=tools/ci/lib.sh
. tools/ci/lib.sh
# shellcheck source=tools/ci/sast.sh
. tools/ci/sast.sh
ci_trap

HERE=build/pvs-studio
SERVER=https://files.pvs-studio.com/deb/pool/pvs-studio/p/pvs-studio
VERSION=$(pin pvs_studio)
SHA256=$(pin pvs_studio_sha256)
DATABASE=build/sast/compile_commands.json

sast_secret PVS-Studio

ci_stage "PVS-Studio $VERSION"
rm -rf "$HERE"
mkdir -p "$HERE/report"
curl -fsSL --retry 3 --proto '=https' -o "$HERE/pvs.deb" "$SERVER/pvs-studio-$VERSION-amd64.deb" \
  || ci_fail "PVS-Studio $VERSION did not download. When its server has only a newer one, pvs_studio and pvs_studio_sha256 in thirdparty/FROZEN_VERSIONS.md take that one's: $SERVER/../../../../dists/viva64-release/pvs-studio/binary-amd64/Packages says both"
echo "$SHA256  $HERE/pvs.deb" | sha256sum -c - \
  || ci_fail "what downloaded is not the PVS-Studio that thirdparty/FROZEN_VERSIONS.md pins"
dpkg -x "$HERE/pvs.deb" "$HERE/tool"
export PATH="$PWD/$HERE/tool/usr/bin:$PATH"
pvs-studio-analyzer --version

ci_stage "Its licence"
# The key is what comes after the last space: the name may have spaces of its own.
pvs-studio-analyzer credentials -o "$HERE/licence" \
  "${PVS_STUDIO_CREDENTIALS% *}" "${PVS_STUDIO_CREDENTIALS##* }" > /dev/null \
  || ci_fail "PVS-Studio does not take the licence: PVS_STUDIO_CREDENTIALS has to be the name, a space and the key"
unset PVS_STUDIO_CREDENTIALS

sast_database "$DATABASE"

ci_stage "The analysis"
status=0
pvs-studio-analyzer analyze -f "$DATABASE" -l "$HERE/licence" -o "$HERE/report/raw.log" -j"$(getconf _NPROCESSORS_ONLN)" \
  -e "$PWD/thirdparty" -e "$PWD/raymob" -e "$PWD/ios" || status=$?
rm -f "$HERE/licence"
# pvs-studio-analyzer --help says what each is.
case "$status" in
  0) ;;
  2) ci_warning "PVS-Studio" "its licence ends in less than a month. It is asked for again, for another year, at https://pvs-studio.com/en/order/open-source-license/" ;;
  3) ci_fail "PVS-Studio could not analyse some of the files: the log above names them" ;;
  5) ci_fail "PVS-Studio's licence has ended. It is asked for again, for another year, at https://pvs-studio.com/en/order/open-source-license/" ;;
  7|8) ci_fail "PVS-Studio found nothing to analyse in $DATABASE" ;;
  *) ci_fail "PVS-Studio failed (status $status)" ;;
esac

ci_stage "The report"
# In two steps, as its documentation says: only the JSON can be given paths that begin at the repository.
plog-converter "$HERE/report/raw.log" -t json -n relative -o "$HERE/report" -R toRelative -r "$PWD"
mkdir -p "$HERE/sarif"
plog-converter "$HERE/report/relative.json" -t sarif -n pvs-studio -o "$HERE/sarif" -r file://
python3 tools/codeql_report.py "$HERE/sarif"
ci_output report true
