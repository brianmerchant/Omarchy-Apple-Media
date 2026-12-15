# Source provenance and publication status

Historical experimental development snapshot. The independent media stack
is discontinued; use current Aurora for supported features. See the
[focused roadmap](../ROADMAP.md) before using any historical patches.
The recipes and patch application instructions below describe the old
baseline only, not a recommended installation.
Not an official Omarchy, Aurora or Asahi release.

## Kernel

Aurora 11 upstream parent:
d597464f3dda6883e3f9ea6b33a6fe53a4657561

DDC series final commit:
e51a329a83b78fc70badcbfbd38d624e82541404

Media series final commit:
eca8056e8a78978193a197bb995d86b31b1ff362

Apply ddc-series.patch followed by media-series.patch.
Original commit authorship is retained.

The files in patches/kernel/provenance are historical
integration inputs, not additional patches to apply.

The kernel package recipe is preserved for development.
Portable packaging and independent clean-build reproduction
remain pending. Do not install blindly or replace firmware.

## VA-API

Base: c653eaa6234a02b5f31f77a8aa23f7a744650e87

Apply 0001-hevc444.patch followed by 0002-avd422.patch.

The historical build and test scripts require adaptation
to the local source checkout and synthetic test fixtures.
The historical binary-repack recipe is not a standalone
source package. Stock binaries are not distributed.

## FFmpeg

Base: n9.1
Proposed packaging release: 2.6

The complete patch replay was verified against the working
development source. A clean package build remains pending.

## btop

Base: v1.4.8
cf1da5900b1e9eaa1c20fd7148dd812b43340b8a

The full apple-media.patch includes the AGX source addition.
The separately preserved source file is for reference.

Media frame completions and powered residency are not
measurements of actual hardware utilization.

## Experiments

The AVE segment dispatcher demonstrates offline parallel
closed-GOP encoding, not same-picture hardware splitting.

The ProRes cached-capture experiment is NOT production safe.
Do not install an experimental replacement module based
on this patch without completing the DMA/VB2 safety audit.

## Licensing

Original component licenses, copyright notices and
upstream attribution apply. This repository does not
relicense third-party source code under a blanket license.

No proprietary firmware or compiled packages are included.
