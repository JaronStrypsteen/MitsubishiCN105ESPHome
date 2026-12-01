# Releasing

1. Update the version in
   `custom_components/mitsubishi_climate_proxy/manifest.json`.
2. Move the relevant entries from `## [Unreleased]` to a new
   `## [X.Y.Z] - YYYY-MM-DD` section in `CHANGELOG.md`.
3. Commit the version and changelog changes.
4. Create and push a matching tag, for example `v2026.11.1`.
5. The `Release` workflow validates that the tag, manifest version, and
   changelog section agree, then creates a GitHub release from that section.

The workflow fails closed: a missing/empty changelog section or a manifest
version mismatch prevents publishing.
