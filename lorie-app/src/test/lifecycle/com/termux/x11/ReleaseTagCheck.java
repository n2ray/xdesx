package com.termux.x11;

public class ReleaseTagCheck {
    private static final String TAG = "https://github.com/n2ray/xdesx/releases/tag/";

    private static void check(boolean ok, String what) {
        if (!ok) throw new AssertionError(what);
    }

    public static void main(String[] args) {
        check("1.1.1".equals(ReleaseTag.version(TAG + "v1.1.1")), "version");
        check(ReleaseTag.versionCode(TAG + "v1.1.1") == 11101999, "the code of the published 1.1.1");
        check(ReleaseTag.versionCode(TAG + "v1.1.2") > 11102001, "a release is above its own beta.1");
        check(ReleaseTag.versionCode(TAG + "v1.1.1") < 11102001, "a beta is above the release before it");
        check(ReleaseTag.versionCode(TAG + "v1.2.0") > ReleaseTag.versionCode(TAG + "v1.1.99"), "order");
        for (String other : new String[] {null, "", TAG, TAG + "v1.1.2-beta.1", TAG + "xdesx-ubuntu-apps-r2", TAG + "v1.1.1/x",
                TAG + "v1.1.100", "https://github.com/n2ray/xdesx/releases", "https://example.com/n2ray/xdesx/releases/tag/v9.0.0"}) {
            check(ReleaseTag.version(other) == null && ReleaseTag.versionCode(other) == 0, "no release: " + other);
        }
    }
}
