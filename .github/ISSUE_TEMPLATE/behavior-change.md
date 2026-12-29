---
name: Behavior change
about: Describe behavior, correctness, and impact.
title: ''
labels: ''
assignees: ''
---

<!--
Every behavior change requires a GitHub issue. No exceptions.
Keep this issue focused; explain its value without relying on a patch or commit
message. Identify unknowns and omit confidential customer data.
-->

## Current and proposed behavior

Explain the problem, what ELD does today, and what it should do instead.

## Impact and affected configurations

- What do users observe, and how can they tell whether they are affected?
- Which versions, targets, options, linker scripts, and inputs are affected?
- Which projects or toolchains are affected? Separate confirmed from suspected impact.

## Correctness implications

Explain the violated semantics or limitation and consequences for output or runtime
behavior, including silent errors. Distinguish correctness fixes from new features
or intentional behavior changes.

## Reproduction or motivating example

Provide inputs, ELD version/commit, target, environment, exact commands, and actual
versus expected results. If unavailable, describe the evidence and missing details.

## What the behavior change will do

Describe the fix in user-facing terms, its scope, and compatibility or workflow
changes. Identify open questions if the solution is still under investigation.

## Adoption and backport considerations

State who should adopt the change and why, severity, urgency, workarounds, and
backport recommendations. Identify candidate branches, dependencies, risks, or unknowns.

## Validation and incremental delivery

Describe required regression coverage. For a patch series, outline focused,
independently reviewable and testable increments and dependencies where practical.
Link related issues/PRs; keep unrelated changes separate.
