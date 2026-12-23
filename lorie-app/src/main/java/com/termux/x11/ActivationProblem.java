package com.termux.x11;

/** A failed start is distinct from losing a pairing. Only adbd can establish the latter. */
final class ActivationProblem {
    final String message;
    final boolean noPort;

    ActivationProblem(String message) {
        this(message, false);
    }

    private ActivationProblem(String message, boolean noPort) {
        this.message = message;
        this.noPort = noPort;
    }

    static ActivationProblem afterDiscovery(boolean advertised, boolean reachedTls, String failure, String noPort) {
        // Unrelated loopback listeners do not count as a debugging port. Preserve a
        // specific connection failure if an advertised port or a TLS peer was found.
        if (failure == null || (!advertised && !reachedTls)) return new ActivationProblem(noPort, true);
        return new ActivationProblem(failure);
    }
}
