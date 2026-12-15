# Development roadmap

## Completed and validated

- DDC/CI integration
- Apple media engine integration
- AVE1 shared performance-domain correction
- Experimental HEVC 8-bit 4:4:4 hardware decoding
- Experimental H.264 and HEVC 10-bit 4:2:2 hardware decoding
- Native FFmpeg dual-engine ProRes and MJPEG encoding
- Apple GPU and media-engine btop telemetry

## Next development milestone

Apple AVE 10-bit 4:2:2 hardware encoding feasibility.

- Audit encoder firmware interface and pixel format handling.
- Determine H.264 and HEVC chroma/profile capabilities.
- Establish correct buffer sizing and DMA safety.
- Validate encoded bitstream syntax and independent decoding.
- Integrate verified support into FFmpeg.

Hardware support for 4:2:2 encoding is not yet established.

## Remaining engineering

- Reproducible source packages
- AVD buffer safety and broader RExt compatibility
- Native multi-engine long-GOP encoding
- Zero-copy hardware transcoding
- Additional Apple Silicon model validation
