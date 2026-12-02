#!/usr/bin/env python3
"""Keep the release archive's name tied to the tag, not to whichever build leg
finished last.

`.github/workflows/release.yml` builds the Windows payload in a matrix (one leg
per game version) and packages it in a single job whose own matrix is `latest`.
The packaging job used to read its version from

    needs.build-windows.outputs.str-version

and that is not a value the caller chooses: GitHub takes a matrix job's output
from the leg that finished last. v1.2.2 shipped exactly that defect - the
release asset was named `SkyrimTogetherNextMod-v1.2.2-sse1.6.1170.zip` while it
carried the "latest" payload, the one with `SkyrimTogetherRuntime_1_5.dll`
inside. A 1.5.x player reads that filename and concludes the package is not for
them, which is the opposite of what the file is.

The name now comes from `git describe --tags` inside the packaging job, so the
tag decides it. This gate holds that arrangement in place:

  * no use of a matrix job's output for the version anywhere in the file,
  * the packaging job has the `id: version` step and it reads the tag,
  * the version assignments interpolate that step's output, and
  * the packaging checkout fetches tags (`fetch-depth: 0`), without which the
    step would see no tag at all.

    python Tools/Scripts/check_release_version_source.py          # the gate
    python Tools/Scripts/check_release_version_source.py --list   # what is checked
"""

from __future__ import annotations

import argparse
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
RELEASE_YML = ROOT / '.github' / 'workflows' / 'release.yml'

# The value GitHub fills in from the last matrix leg to finish. Correct for a
# single-leg matrix and wrong for every other, which is why no line may use it.
AMBIGUOUS_OUTPUT = 'needs.build-windows.outputs.str-version'

# The version assignments inside the packaging steps.
VERSION_ASSIGNMENT = re.compile(r'\$(version|serverVersion)\s*=\s*"\$\{\{\s*([^}]+?)\s*\}\}"')

EXPECTED_SOURCE = 'steps.version.outputs.version'


def package_job_block(text: str) -> tuple[int, str]:
    """Return (first line number, text) of the `package:` job only.

    Steps outside this job may legitimately read the build job's outputs for
    other purposes, so the checks are scoped to the job that names archives.
    """
    lines = text.splitlines()
    start = None
    for index, line in enumerate(lines):
        if re.match(r'^  package:\s*$', line):
            start = index
            break
    if start is None:
        raise SystemExit('release.yml has no package: job')

    end = len(lines)
    for index in range(start + 1, len(lines)):
        if re.match(r'^  [A-Za-z0-9_-]+:\s*$', lines[index]):
            end = index
            break
    return start + 1, '\n'.join(lines[start:end])


def check(text: str) -> list[str]:
    problems: list[str] = []

    for number, line in enumerate(text.splitlines(), start=1):
        if AMBIGUOUS_OUTPUT in line:
            problems.append(
                f'release.yml:{number}: reads {AMBIGUOUS_OUTPUT}, which GitHub fills from the '
                f'last matrix leg to finish - the archive name then depends on scheduling'
            )

    first_line, block = package_job_block(text)

    if 'id: version' not in block:
        problems.append('release.yml: the package job has no step with "id: version"')
    if 'git describe --tags' not in block:
        problems.append('release.yml: the package job does not read the version from the tag')
    if 'GITHUB_OUTPUT' not in block:
        problems.append('release.yml: the package job never writes the version to GITHUB_OUTPUT')

    if not re.search(r'fetch-depth:\s*0\b', block):
        problems.append(
            'release.yml: the packaging checkout does not set fetch-depth: 0, so git describe '
            'sees no tag and the version step cannot work'
        )

    assignments = list(VERSION_ASSIGNMENT.finditer(block))
    if not assignments:
        problems.append('release.yml: the package job assigns no version at all')
    for match in assignments:
        name, source = match.group(1), match.group(2)
        if source != EXPECTED_SOURCE:
            problems.append(
                f'release.yml:${name} is built from "${{{{ {source} }}}}" instead of '
                f'"${{{{ {EXPECTED_SOURCE} }}}}" (first seen in the package job at line '
                f'{first_line + block[: match.start()].count(chr(10))})'
            )

    return problems


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--list', action='store_true', help='describe the checks and exit')
    args = parser.parse_args()

    text = RELEASE_YML.read_text(encoding='utf-8')

    if args.list:
        print('checked:')
        print('  no release.yml line reads a matrix job output as the version')
        print('  the package job has an id: version step that runs git describe --tags')
        print('  $version / $serverVersion interpolate steps.version.outputs.version')
        print('  the packaging checkout sets fetch-depth: 0')
        print(f'  for reference: {len(text.splitlines())} lines in release.yml')
        return 0

    problems = check(text)
    if problems:
        print(f'RELEASE VERSION SOURCE: {len(problems)} problem(s)')
        for problem in problems:
            print(f'  {problem}')
        return 1

    print('RELEASE VERSION SOURCE OK - the archive name is the tag\'s')
    return 0


if __name__ == '__main__':
    sys.exit(main())
