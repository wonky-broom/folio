# Governance of the Folio Document Standard

This `Governance.md` file defines how Draft Specifications become Approved Specifications under Section 9.2 of the [Community Specification License 1.0](./SPEC-LICENSE.md).

## 1. Roles
- **Maintainer / Editor:** Responsible for stewarding `SPEC.md`, `schemas/`, and conformance fixtures, triaging issues, and publishing releases. Founding Editor: Robert Zamperoni.
- **Contributors:** Any individual or organization submitting issues, pull requests, or test fixtures under the Community Specification License 1.0.

## 2. Specification Lifecycle
1. **Working Draft (`1.0-draft`):** Active development; breaking changes permitted.
2. **Release Candidate (`1.0-rcN`):** Feature-complete draft open for public implementer review and interoperability testing.
3. **Approved Specification (`1.0`):** A Release Candidate becomes an **Approved Specification** when:
   - All open normative blockers have been resolved and documented in the repository;
   - A public review period of at least **30 calendar days** has elapsed since the final Release Candidate was tagged;
   - At least **two independent implementations** (or one reference implementation plus an independent verifier/reader) pass the golden conformance suite in `tests/fixtures/`; and
   - The Maintainer(s) merge the release commit removing the `-rcN` suffix and publish a signed git tag (e.g., `spec-v1.0`).

## 3. Versioning & Compatibility
- **Minor revisions (`1.1`, `1.2`, ...)** MUST be strictly additive and backward-compatible with `1.0` readers.
- **Major revisions (`2.0`)** require a new Release Candidate cycle and public review period.
- All changes to `SPEC.md` and `schemas/` MUST be made via public pull requests with clear rationale and updated conformance tests.

## 4. Licensing
- Specification text and schemas: **Community Specification License 1.0** (`SPEC-LICENSE.md`).
- Reference implementation (`libfolio`, `folio` CLI, `web/`, `tests/`): **Apache License 2.0** (`LICENSE`).
