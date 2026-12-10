// SPDX-License-Identifier: GPL-3.0-only
package org.json;

/** Thrown where android's org.json throws it; the checks only ever catch it. */
public class JSONException extends Exception {
    public JSONException(String message) { super(message); }
}
