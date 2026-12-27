# Security policy

## Supported versions

The latest release and the current `main` branch get security fixes. Older releases do not.

## Reporting a vulnerability

Report privately through GitHub: open the repository's **Security** tab and choose
**Report a vulnerability**. Do not open a public issue for a security problem.

Include the version of Valve32, your macOS version and Mac model, and the steps to reproduce.

## Scope

A report matters most for:

- The engine (`src/engine/`), which runs the games' code and passes their calls on to macOS.
  A game is not kept in a sandbox: it can do what any program of yours can.
- Files and answers from outside that the hub reads: Steam's files, the older depots, artwork
  and the update check (`src/hub/`).
- The scripts that fetch build tools (`scripts/`), and the release on GitHub.

The games are decades old and have flaws of their own, for example in what they accept from a
server. Report those to Valve. Playing only on servers you trust is the best protection.
