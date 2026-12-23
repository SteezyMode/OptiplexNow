# Bruiser development instructions

## Project purpose

Bruiser is personal household entertainment software.
It is not a commercial product.

Canonical project:
https://github.com/SteezyMode/Bruiser

Stable baseline: December 23, 2026.
Desktop version: 1.23.3+pr309.1839.

## Requirements

- Preserve working desktop, web and Steam Deck clients.
- Tailscale is the sole user-facing authentication.
- Preserve authenticated host-side authorization.
- Avoid manual pairing, approval and separate logins.
- Preserve the persistent owner Steam workspace.
- Preserve media libraries and VPN-isolated downloads.
- Keep SubHub independent.

## Development

- Fix demonstrated problems or explicitly requested features.
- Prefer small, reversible changes.
- Reuse existing implementations and upstream software.
- Avoid unnecessary frameworks, services and abstractions.
- Do not automatically create issues, roadmaps or milestones.
- Keep documentation concise and useful to a human.
- Preserve legacy package names where compatibility requires.
- Keep stable releases separate from development.

## Safety

- Never modify live infrastructure without owner approval.
- Preserve working configurations and provide rollback.
- Never commit credentials, cookies, keys or private user data.
- Keep privileged host operations narrowly authorized.
- Downloader traffic must remain VPN-isolated and fail closed.
- Do not expose unrestricted Docker or Wolf management access.

## Verification

- Distinguish CI results from physical device testing.
- Test actual user-facing behavior where possible.
- Report failures and unverified behavior accurately.
- Do not claim full recovery without a restoration test.

## Historical documentation

Previous commercial roadmaps, alpha acceptance contracts
and onboarding requirements are historical references,
not active development requirements.

See docs/archive/AGENTS-private-alpha.md.

Optimize for a working, safe, understandable household
system, not the appearance of development progress.
