// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.hardware.input.InputManager;
import java.lang.reflect.Method;

/**
 * Shell-only device routing. Resolve the matching removal operation before changing
 * any association so a missing OEM method cannot leave an input device redirected.
 */
final class InputAssociations {
    private final InputManager service;
    private final Method add, remove;

    // Use the same manager that reports device changes. These routing operations
    // are still non-SDK, but the client no longer binds to a vendor's IInputManager ABI.
    static InputAssociations descriptors(InputManager service) throws ReflectiveOperationException {
        return new InputAssociations(service,
                InputManager.class.getMethod("addUniqueIdAssociationByDescriptor", String.class, String.class),
                InputManager.class.getMethod("removeUniqueIdAssociationByDescriptor", String.class));
    }

    static InputAssociations ports(InputManager service) throws ReflectiveOperationException {
        return new InputAssociations(service,
                InputManager.class.getMethod("addUniqueIdAssociationByPort", String.class, String.class),
                InputManager.class.getMethod("removeUniqueIdAssociationByPort", String.class));
    }

    private InputAssociations(InputManager service, Method add, Method remove) {
        if (service == null) throw new IllegalStateException("input service unavailable");
        this.service = service;
        this.add = add;
        this.remove = remove;
    }

    void route(String device, String display) throws ReflectiveOperationException {
        if (display == null || display.isEmpty()) throw new IllegalArgumentException("missing display id");
        add.invoke(service, device, display);
    }

    void remove(String device) throws ReflectiveOperationException {
        remove.invoke(service, device);
    }
}
