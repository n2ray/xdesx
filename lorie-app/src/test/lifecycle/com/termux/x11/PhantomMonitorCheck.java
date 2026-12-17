package com.termux.x11;

public final class PhantomMonitorCheck {
    public static void main(String[] args) {
        for (String off : new String[]{"0", " false ", "false", "FALSE", "False"})
            if (!Boolean.FALSE.equals(PhantomMonitor.read(off))) throw new AssertionError(off);
        for (String on : new String[]{"1", " true ", "true", "TRUE", "True"})
            if (!Boolean.TRUE.equals(PhantomMonitor.read(on))) throw new AssertionError(on);
        for (String unknown : new String[]{null, "", " ", "2", "invalid"})
            if (PhantomMonitor.read(unknown) != null)
                throw new AssertionError("Unexpected monitor flag: " + unknown);
    }
}
