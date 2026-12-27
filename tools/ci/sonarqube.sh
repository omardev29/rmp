#!/usr/bin/env bash
# What .github/workflows/sonarqube.yml runs, the framework's alone: our C++, our Python and the scripts,
# sent to SonarQube Cloud, which says what it thinks of them on its own page and on the pull request.
#
#   rmp ci sonarqube    in the build image, with SONAR_TOKEN in the environment
#
# sonar-project.properties says what is read, and tools/sonar_coverage.py what the tests run of it. The
# scanner is free software and is in the image. The analyzer of C++ is not: the scanner downloads it from
# the server here, in the run that uses it. There is no build wrapper: how each file is compiled is our own
# compile_commands.json.

set -euo pipefail
cd "$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
# shellcheck source=tools/ci/lib.sh
. tools/ci/lib.sh
# shellcheck source=tools/ci/sast.sh
. tools/ci/sast.sh
ci_trap

sast_secret SonarQube
command -v sonar-scanner > /dev/null || ci_fail "no sonar-scanner here: the build image carries it"
sast_database build/sast/compile_commands.json

# SonarQube runs no test: of what they run it knows what it is told.
ci_stage "What the tests run of the C++"
bash tools/coverage_check.sh --measure
python3 tools/sonar_coverage.py cxx build/coverage/coverage.lcov build/sast/coverage-cxx.xml
ci_stage "What the tests run of the Python"
python3 tools/sonar_coverage.py python build/sast/coverage-python.xml

ci_stage "The analysis"
# It asks git who wrote each line, and git answers nothing about a folder of another user's, which the
# checkout is in a container. Said for this run alone.
export GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0=safe.directory GIT_CONFIG_VALUE_0="$PWD"
# The Java the scanner brings: the image's own is 17, for Android, and the analysis wants 21.
sonar-scanner -Dsonar.scanner.javaExePath=/opt/sonar-scanner/jre/bin/java \
  || ci_fail "SonarQube's analysis did not end: the log above says why. If it is about automatic analysis, the project on sonarcloud.io has it on: Administration, Analysis Method"
