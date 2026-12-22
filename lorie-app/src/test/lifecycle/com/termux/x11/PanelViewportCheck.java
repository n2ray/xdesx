package com.termux.x11;

public final class PanelViewportCheck {
    private static final String ID = "local:12345";
    private static final String AOC = "DisplayViewport{type=EXTERNAL, valid=true, isActive=true, displayId=402, " +
        "uniqueId='local:12345', physicalPort=21, orientation=0, densityDpi=0, xDpi=89.073975, yDpi=85.06046, " +
        "logicalFrame=Rect(0, 0 - 2560, 1440), physicalFrame=Rect(0, 32 - 2560, 1407), deviceWidth=2560, deviceHeight=1440}";

    private static void skip(String from, String to) {
        if (from.equals(to) || !AOC.contains(from) || PanelViewport.squeezed(AOC.replace(from, to), 402, ID) != null)
            throw new AssertionError(from + " -> " + to);
    }

    public static void main(String[] args) {
        String list = "mViewports=[" + AOC.replace("EXTERNAL", "INTERNAL") + ", " + AOC + "]";
        PanelViewport v = PanelViewport.squeezed(list, 402, ID);
        if (v == null || v.top != 32 || v.bottom != 1407 || v.width != 2560 || v.height != 1440)
            throw new AssertionError("AOC or restore frame");
        if (PanelViewport.squeezed(list, 403, ID) != null || PanelViewport.squeezed(list, 402, null) != null)
            throw new AssertionError("not our display");
        String horizontal = AOC.replace("89.073975", "90").replace("85.06046", "100")
                .replace("0, 32 - 2560, 1407", "128, 0 - 2432, 1440");
        if (PanelViewport.squeezed(horizontal, 402, ID) == null) throw new AssertionError("pillarbox");
        skip("EXTERNAL", "VIRTUAL");
        skip("valid=true", "valid=false");
        skip("isActive=true", "isActive=false");
        skip("orientation=0", "orientation=1");
        skip("local:12345", "local:54321");
        skip("85.06046", "89.073975");
        skip("85.06046", "88");
        skip("85.06046", "0");
        skip("85.06046", "n/a");
        skip("deviceWidth=2560", "deviceWidth=1920");
        skip("deviceHeight=1440", "deviceHeight=99999999999");
        skip("0, 32 - 2560, 1407", "0, 0 - 2560, 1440");
        skip("0, 32 - 2560, 1407", "0, 43 - 2560, 1418");
        skip("0, 32 - 2560, 1407", "0, 180 - 2560, 1260");
        skip("0, 32 - 2560, 1407", "20, 32 - 2540, 1407");
        skip("logicalFrame=Rect(0, 0 - 2560, 1440)", "logicalFrame=Rect(0, 0 - 1920, 1080)");
    }
}
