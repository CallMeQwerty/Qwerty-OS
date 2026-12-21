# Security policy

Qwerty OS is a hobby operating system for learning and experimenting. Everything runs
in kernel mode (ring 0) without memory protection for now, so do not use it to
store or process sensitive data.

## Supported versions

Only the latest release gets fixes. Older releases are not patched; upgrade to the
latest one.

| Version | Supported |
|---|---|
| Latest release | Yes |
| Older releases | No |

## Reporting a vulnerability

Report vulnerabilities privately through
[GitHub security advisories](https://github.com/CallMeQwerty/Qwerty-OS/security/advisories/new).
Do not open a public issue for them.

Please include:

- the affected version or commit
- how to reproduce the problem, ideally with a serial log
- what an attacker could achieve with it

The maintainer aims to answer within 14 days. Confirmed issues are fixed in the next
release and credited to the reporter, unless you prefer otherwise.

This is a volunteer project: there is no bug bounty.
