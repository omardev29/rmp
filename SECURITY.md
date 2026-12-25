# Security policy

## Reporting a vulnerability

**In private**, never in an issue, a pull request or a discussion:
<https://github.com/omardev29/rmp/security/advisories/new>, which is *Report a vulnerability* in the
repository's Security tab. Only you and the maintainer see it.

Say what somebody could do with it, how to make it happen (a file, a program, the steps), and the
commit or the version. A fix is welcome in the same report.

## What happens then

- You have an answer within 14 days: whether it is one, and what comes next.
- A fix goes into `main`, or you are told why it takes longer, within 90 days.
- It is made public when the fix is out, as an advisory of this repository, with your name in it if
  you want it there. Please keep it to yourself until then, or for those 90 days.

## What counts

- A file that a game opens -- a map, a sprite sheet, a save, a dialogue, a sound, a font -- and that
  makes it read or write outside its memory, or run something.
- `rmp`, or one of its installers, running or writing what it was not asked to.
- A workflow of this repository that lets somebody else's code reach a secret or a release.
- A known vulnerability in a library of `thirdparty/`, when a game made with this can be reached
  through it.

A crash that ends the game and nothing more is a bug: open an issue. What a game does with its own
code is that game's.

## Supported versions

The newest commit of `main` and the newest release. This framework is experimental, and nothing is
fixed in older ones: a game takes the fix with `rmp upgrade` and `rmp update`.
