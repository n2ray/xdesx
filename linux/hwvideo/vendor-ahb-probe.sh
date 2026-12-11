#!/bin/sh
# Run the AHardwareBuffer probe from the desktop terminal of a vendor session.
#
#   sh ~/cbt/vendor-ahb-probe.sh            # or: AHB_PROBE_NO_LAYER=1 sh ~/cbt/vendor-ahb-probe.sh
#   sh ~/cbt/vendor-ahb-probe.sh > /tmp/ahb-probe.out 2>&1
#
# The desktop terminal already exports the bundle's Vulkan environment (xdesk-session sources xdesx-gpu-env), so
# sourcing it here is only insurance for a plain root shell. AHB_PROBE_NO_LAYER=1 takes the vendor WSI layer out of
# the instance, which is worth one rerun if a case fails inside vkCreateShaderModule or vkCreateComputePipelines.
set -u
probe=${AHB_PROBE:-/home/xdesk/cbt/ahb-probe}
if [ ! -x "$probe" ]; then
	printf 'no probe binary at %s (build it with build-vendor-ahb-probe.sh)\n' "$probe" >&2
	exit 4
fi
if [ ! -e /system/lib64/libnativewindow.so ]; then
	printf 'warning: /system is not mounted here. This is not a vendor session shell; run it from the desktop\n' >&2
	printf '         terminal after choosing the Qualcomm driver and restarting Ubuntu.\n' >&2
fi
if [ -z "${HYBRIS_ANDROID_SDK_VERSION:-}" ]; then
	sdk=$(sed -n 's/^ro\.build\.version\.sdk=//p' /system/build.prop 2>/dev/null | head -n 1)
	if [ -n "$sdk" ]; then
		HYBRIS_ANDROID_SDK_VERSION=$sdk
		export HYBRIS_ANDROID_SDK_VERSION
	fi
fi
if [ -r /usr/local/bin/xdesx-gpu-env ]; then
	# shellcheck disable=SC1091
	. /usr/local/bin/xdesx-gpu-env || printf 'warning: xdesx-gpu-env refused to set up the bundle\n' >&2
fi
if [ "${AHB_PROBE_NO_LAYER:-0}" = 1 ]; then
	VK_LOADER_LAYERS_DISABLE="${VK_LOADER_LAYERS_DISABLE:+$VK_LOADER_LAYERS_DISABLE,}VK_LAYER_window_system_integration"
	export VK_LOADER_LAYERS_DISABLE
fi
exec "$probe"
