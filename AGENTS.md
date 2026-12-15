# Development research protocol

Applies to all new development, ports, driver changes, reverse engineering,
and substantial modifications in this repository.

## Mandatory pre-implementation gate

1. Define the user's actual requirement, target hardware, operating system,
   upstream base, and acceptable alternatives. Do not confuse feasibility
   with necessity.
2. Search current public repositories, forks, branches, recent releases,
   open and merged pull requests, issues, and alternative implementations.
   For fast-moving dependencies, inspect the latest upstream source, not
   just our pinned historical baseline. Record the date and exact revision.
3. Inspect relevant source and tests. Distinguish implemented, available in
   a released package, hardware-validated, partially supported, actively
   in development, unsupported, and unknown. A search with no results
   does not prove novelty.
4. Identify reusable work, licensing, hardware/firmware compatibility,
   integration cost, and the smallest actual gap. Prefer reuse,
   adaptation, or upstream contribution to parallel implementations.
5. Present an evidence-backed gap analysis with source links, recommended
   approach, remaining uncertainties, and expected testing/build/reboot
   burden. If research access is unavailable, state the blocker; do not
   claim a verified gap.
6. Do not begin substantial implementation or request hardware builds,
   tests, or reboots until the gap is justified and the user has approved
   the proposed direction. Explicit prior approval of that researched
   direction suffices. Research and documentation may proceed without
   another confirmation.

## During implementation

- Recheck upstream before each major milestone, before an expensive build
  or new hardware qualification campaign, and when resuming after a break.
  If upstream has changed, reassess the relevant source and PRs.
- Stop redundant work immediately if an existing solution is found.
  Explain the overlap and prefer integrating it. Do not conceal sunk costs
  or continue solely because work has already started.
- Reuse previous test results only for the same relevant configuration.
  Collect missing evidence in batches; avoid unnecessary OS switching,
  builds, reboot cycles, repeated benchmarks, and agent usage.
- Make narrowly scoped, reversible changes. Preserve original authorship,
  licenses, and tested checkpoints. Never represent an untested result
  as verified.
- Keep research evidence and the decision record in the project alongside
  the work, including upstream references, pinned revisions, and actual
  test limitations. Check existing records before repeating research.

## Current repository scope

This is a preserved experimental HEVC extension project, not a separate
media distribution. Read ROADMAP.md before proposing work. M1 Max is the
only locally validated hardware. No broad capability audit or duplicate
media-stack development is planned. Recheck the two documented HEVC gaps
against current upstream before resuming either one.
