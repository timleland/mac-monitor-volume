# Security policy

## Supported versions

Mac Monitor Volume is preview software. Security fixes are applied to the most
recent source version only.

## Reporting a vulnerability

Use GitHub's private vulnerability reporting for the repository once it is
enabled. Please include the affected version, macOS version, reproduction steps,
and expected impact.

Do not include exploit details, credentials, or sensitive logs in a public
issue. If private vulnerability reporting is unavailable, open a public issue
containing only a request for a private maintainer contact.

## Privileged components

The installer uses administrator authorization to place the HAL driver under
`/Library/Audio/Plug-Ins/HAL` and the helper under `/Library/Application Support`.
The runtime helper itself runs in the signed-in user's launch-agent domain.
