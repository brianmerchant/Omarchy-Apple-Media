from pathlib import Path
import sys

root = Path(sys.argv[1])
avd = root / "drivers/media/platform/apple/avd"

def replace(path, old, new):
    s = path.read_text()
    assert s.count(old) == 1, f"Unexpected source: {path}: {old}"
    path.write_text(s.replace(old, new))

replace(
    avd / "avd-drv.c",
    "bool avd_experimental_444;",
    "bool avd_experimental_444 = true;"
)

replace(
    avd / "avd.h",
    "#define AVD_EXP444_DEFAULT_MAX_DIM\t2048",
    "#define AVD_EXP444_DEFAULT_MAX_DIM\t4096"
)

replace(
    avd / "avd-drv.c",
    "default 0 = stock behaviour",
    "default 1 = enabled"
)

replace(
    avd / "avd-drv.c",
    "default 2048, at most 4096",
    "default 4096, at most 4096"
)

marker = "\tavd_hevc_normalize_slices(&run, payload);"

guard = (
    "\tif (avd_experimental_444 &&\n"
    "\t    run.sps->chroma_format_idc == 3 &&\n"
    "\t    (run.sps->pic_width_in_luma_samples > 2048 ||\n"
    "\t     run.sps->pic_height_in_luma_samples > 2048) &&\n"
    "\t    payload > 2U * 1024 * 1024) {\n"
    "\t\tdev_err_ratelimited(ctx->dev->dev,\n"
    "\t\t    \"HEVC 444: large-picture FIFO safety limit exceeded\\n\");\n"
    "\t\tret = -EINVAL;\n"
    "\t\tgoto complete;\n"
    "\t}\n\n"
)

replace(avd / "avd-hevc.c", marker, guard + marker)

dt = root / "arch/arm64/boot/dts/apple/t6001.dtsi"

with dt.open("a") as f:
    f.write("""
#if defined(APPLE_USE_PMP) && !defined(APPLE_T6000_SUBSET)
&pmp_report_venc_sys {
	/delete-property/ power-domains;
};

&ave1 {
	power-domains = <&ps_venc1_dma>, <&ps_venc1_pipe4>,
			<&ps_venc1_pipe5>, <&ps_venc1_me0>,
			<&ps_venc1_me1>, <&pmp_report_venc_sys>;
	power-domain-names = "dma", "pipe4", "pipe5", "me0", "me1", "perf";
};
#endif
""")

print("Unified AVD defaults and AVE performance fix applied")
