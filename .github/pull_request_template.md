<!--
Every behavior change requires a GitHub issue. No exceptions.
Explain impact without relying on the patch or commit messages. Keep patches
focused and deliver functionality incrementally wherever practical.
-->

## Behavior change summary

Describe the problem and this patch's focused solution.

## Corresponding GitHub issue

Link every behavior change's issue: `Fixes #<number>` for full resolution,
`Refs #<number>` for partial work. If there is no behavior change, explain why.

## Behavior, correctness, and impact

- **Before/after:** Describe observed behavior, correctness risks (including silent
  errors), and what this change resolves.
- **Affected users:** List versions, targets, configurations, and projects; explain
  how users identify applicability. Separate confirmed from suspected impact.
- **Compatibility:** Describe output, option, or workflow changes and migration
  steps, or state that none are expected.

## Impact study

For each item, record findings and updates/tests, or explain why it is not relevant
(not just "N/A"). Check only after assessment; identify remaining gaps.

- [ ] Runtime behavior and test impact assessed.

  Describe execution impact, tests needed/added, commands, and results. Explain
  omitted tests and remaining risks, or why runtime impact is not relevant.

- [ ] Documentation impact assessed.

  List needed/completed guide, option, or example updates, or explain non-relevance.

- [ ] Diagnostics impact assessed.

  Describe error/warning wording or emission changes and tests/results, or explain
  non-relevance.

- [ ] Linker map file impact assessed.

  Describe content, format, or consumer changes and tests/results, or explain
  non-relevance.

## Patch scope and incremental delivery

State scope, dependencies, and follow-ups. Keep unrelated changes separate; explain
any inseparable changes. For a series, identify this increment and how it can be
independently reviewed and tested wherever practical.

## Validation

List regression/integration tests, exact commands, and results. Explain coverage,
tests not run, and remaining gaps. Reference impact-study results where appropriate.

## Adoption, backports, and release notes

State who should adopt this change and why, urgency, workarounds, and backport
recommendations (branches, dependencies, risks, or unknowns). Apply the appropriate
labels from `.github/release.yml` for automatically generated release notes.

## Author checklist

- [ ] Every behavior change has an issue; absence of behavior changes is explained.
- [ ] Issues explain behavior, correctness, and impact without relying on patches.
- [ ] Patch scope, incremental delivery, and dependencies are documented.
- [ ] Impact studies, validation results, and gaps are documented.
- [ ] Applicability, compatibility, adoption, and backports are addressed.
- [ ] Appropriate labels from `.github/release.yml` are applied for release notes.
