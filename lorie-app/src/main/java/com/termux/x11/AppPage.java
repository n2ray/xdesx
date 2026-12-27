// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.graphics.Rect;
import android.view.accessibility.AccessibilityNodeInfo;
import android.view.accessibility.AccessibilityNodeInfo.AccessibilityAction;
import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/** One reading of a window: its text and its controls, in order. A row is "text" or [ref, "text", "click,type"].
 *  A control keeps its ref for the whole session, so a later reading only has to say what changed. */
final class AppPage {
    /** Refs of a session. AccessibilityNodeInfo compares by its window and node ids. */
    static final class Refs {
        private final Map<AccessibilityNodeInfo, Integer> known = new HashMap<>();
        private int of(AccessibilityNodeInfo node) { return known.computeIfAbsent(node, n -> known.size() + 1); }
    }

    /** Where a view is in the tree, and when its parent draws it. */
    private static final class Place {
        final Place up;
        final int depth, drawn;
        Place(Place up, int drawn) { this.up = up; this.drawn = drawn; depth = up == null ? 0 : up.depth + 1; }
        boolean in(Place other) {
            Place p = this;
            while (p != null && p.depth > other.depth) p = p.up;
            return p == other;
        }
        /** Drawn later than the other, neither one inside the other. */
        boolean over(Place other) {
            if (in(other) || other.in(this)) return false;
            Place a = this, b = other;
            while (a.depth > b.depth) a = a.up;
            while (b.depth > a.depth) b = b.up;
            while (a.up != b.up) { a = a.up; b = b.up; }
            return a.drawn > b.drawn;
        }
    }

    static final class Row {
        final AccessibilityNodeInfo node;
        final String text, does;
        final boolean recycled;
        private final Place place;
        Row(AccessibilityNodeInfo node, String text, String does, boolean recycled, Place place) {
            this.node = node; this.text = text; this.does = does; this.recycled = recycled; this.place = place;
        }
        /** The same control still means the same thing. A list reuses its rows for other content, a button does not. */
        boolean still(Row now) { return now != null && (!recycled || text.equals(now.text)); }
    }

    private static final int NODES = 3000, ROWS = 400, TEXT = 30000, JOINED = 300, TOTAL = 40000; // one long text leaves room for the controls after it
    final int window;
    private final Rect whole;
    final Map<Integer, Row> rows = new HashMap<>();
    private final List<Integer> order = new ArrayList<>();
    private final Map<Place, AccessibilityNodeInfo> touchable = new HashMap<>();
    private final Refs refs;
    private int visited, total;
    private boolean truncated;

    AppPage(AccessibilityNodeInfo root, Refs refs) {
        this.refs = refs;
        window = root.getWindowId();
        whole = box(root);
        walk(root, "", false, null);
        for (Map.Entry<Place, AccessibilityNodeInfo> cover : touchable.entrySet()) under(cover.getKey(), cover.getValue());
        order.retainAll(rows.keySet());
    }

    private static Rect box(AccessibilityNodeInfo n) {
        Rect box = new Rect();
        n.getBoundsInScreen(box);
        return box;
    }

    /** No finger reaches what lies wholly under something that takes the touch, but an accessibility click would.
     *  Only something with content of its own is a page in front. Without any it may as well be a clear layer that lets
     *  the finger through, which it does not say: what is under it stays. */
    private void under(Place cover, AccessibilityNodeInfo with) {
        if (with.getChildCount() == 0) return;
        Rect box = box(with);
        rows.values().removeIf(row -> cover.over(row.place) && box.contains(box(row.node)));
    }

    /** One space for any gap, but line breaks stay: they are the paragraphs and lists of a long text. */
    static String clean(CharSequence s) {
        if (s == null) return "";
        return s.toString().replaceAll("[\\u200e\\u200f\\u202a-\\u202e\\u2066-\\u2069]", "")
                .replaceAll("\\r\\n?|[\\u2028\\u2029]", "\n").replaceAll("[\\s\\p{Cc}&&[^\n]]+", " ")
                .replaceAll(" ?\n ?", "\n").replaceAll("\n{3,}", "\n\n").trim();
    }

    private String own(AccessibilityNodeInfo n) {
        String text = clean(n.getText());
        if (text.isEmpty()) text = clean(n.getContentDescription());
        if (text.length() <= TEXT) return text;
        truncated = true;
        return text.substring(0, TEXT) + "…";
    }

    private static boolean has(AccessibilityNodeInfo n, AccessibilityAction action) { return n.getActionList().contains(action); }

    private static String does(AccessibilityNodeInfo n) {
        List<String> all = new ArrayList<>();
        if (n.isEnabled()) {
            if (n.isClickable()) all.add("click");
            if (n.isEditable() && has(n, AccessibilityAction.ACTION_SET_TEXT)) all.add("type");
            if (n.isScrollable()) all.add("scroll");
            if (n.isLongClickable() && !n.isEditable()) all.add("hold"); // a field always is
        } else if (n.isClickable() || n.isEditable()) all.add("disabled");
        if (n.isCheckable()) all.add(n.isChecked() ? "checked" : "unchecked");
        else if (n.isSelected() && !all.isEmpty()) all.add("selected"); // its views inherit it
        return String.join(",", all);
    }

    /** The words inside a control that has none of its own, without those of controls inside it. */
    private void inside(AccessibilityNodeInfo n, StringBuilder words, int depth) {
        for (int i = 0; i < n.getChildCount() && depth < 12 && words.length() <= JOINED; i++) {
            AccessibilityNodeInfo child = n.getChild(i);
            if (child == null || !child.isVisibleToUser() || child.isPassword() || !does(child).matches("|hold")) continue;
            String text = own(child);
            if (text.isEmpty()) inside(child, words, depth + 1);
            else words.append(words.length() == 0 ? "" : " ").append(text);
        }
    }

    private void walk(AccessibilityNodeInfo n, String said, boolean recycled, Place up) {
        if (n == null || up != null && up.depth >= 60 || n.getWindowId() != window) return;
        if (++visited > NODES || order.size() >= ROWS || total > TOTAL) { truncated = true; return; }
        if (n.isPassword()) return;
        String here = said;
        Place place = new Place(up, n.getDrawingOrder());
        if (n.isVisibleToUser()) {
            if (n.isClickable()) touchable.put(place, n);
            String text = own(n), does = does(n);
            boolean control = !does.isEmpty();
            if (control && text.isEmpty() && !n.isScrollable()) {
                StringBuilder words = new StringBuilder();
                inside(n, words, 0);
                if (words.length() <= JOINED) text = words.toString();
                if (text.isEmpty()) {
                    // An icon without a description. Its resource name is often the only hint there is.
                    String id = n.getViewIdResourceName();
                    text = id == null ? "" : "#" + id.substring(id.lastIndexOf('/') + 1);
                }
            }
            // Often a whole row takes a click and its words a long press: once is enough
            if ((control && !(does.equals("hold") && said.contains(text))) || (!text.isEmpty() && !said.contains(text))) {
                int ref = refs.of(n);
                if (rows.put(ref, new Row(n, text, does, recycled, place)) == null) order.add(ref);
                total += text.length();
                if (!text.isEmpty()) here = text;
            }
        }
        for (int i = 0; i < n.getChildCount(); i++) walk(n.getChild(i), here, recycled || n.isScrollable(), place);
    }

    /** All rows, or against the last reading of the same window only the new and changed ones. */
    JSONObject view(AppPage last) throws Exception {
        boolean delta = last != null && last.window == window;
        JSONArray out = new JSONArray();
        int same = 0;
        for (int ref : order) {
            Row row = rows.get(ref), old = delta ? last.rows.get(ref) : null;
            if (old != null && old.text.equals(row.text) && old.does.equals(row.does)) { same++; continue; }
            if (row.does.isEmpty()) out.put(row.text);
            else out.put(new JSONArray().put(ref).put(row.text).put(row.does));
        }
        JSONObject view = new JSONObject().put("page", delta ? "changes" : "all").put("rows", out);
        if (delta) view.put("same", same);
        if (delta && !truncated) { // else they may only be unread
            int gone = 0;
            for (int ref : last.rows.keySet()) if (!rows.containsKey(ref)) gone++;
            if (gone > 0) view.put("gone", gone);
        }
        if (truncated) view.put("truncated", true);
        return view;
    }

    /** Whether any of these words is on the page, in any case. */
    boolean shows(JSONArray words) {
        for (int i = 0; i < words.length(); i++) {
            String word = clean(words.optString(i)).toLowerCase(java.util.Locale.ROOT);
            for (Row row : rows.values()) if (row.text.toLowerCase(java.util.Locale.ROOT).contains(word)) return true;
        }
        return false;
    }

    private static boolean sideways(AccessibilityNodeInfo n) {
        AccessibilityNodeInfo.CollectionInfo grid = n.getCollectionInfo();
        return grid != null && grid.getRowCount() == 1 && grid.getColumnCount() > 1
                || (has(n, AccessibilityAction.ACTION_SCROLL_RIGHT) || has(n, AccessibilityAction.ACTION_SCROLL_LEFT))
                && !has(n, AccessibilityAction.ACTION_SCROLL_DOWN) && !has(n, AccessibilityAction.ACTION_SCROLL_UP);
    }

    private static boolean upright(AccessibilityNodeInfo n) {
        AccessibilityNodeInfo.CollectionInfo grid = n.getCollectionInfo();
        return grid != null && grid.getRowCount() > 1 || has(n, AccessibilityAction.ACTION_SCROLL_DOWN) || has(n, AccessibilityAction.ACTION_SCROLL_UP);
    }

    /** What it shows lies below each other. For a list that says nothing about its direction. */
    private static boolean stacked(AccessibilityNodeInfo n) {
        Rect last = null;
        for (int i = 0; i < n.getChildCount(); i++) {
            AccessibilityNodeInfo child = n.getChild(i);
            if (child == null || !child.isVisibleToUser()) continue;
            Rect box = box(child);
            if (box.isEmpty()) continue;
            if (last != null && box.top >= last.bottom) return true;
            last = box;
        }
        return false;
    }

    private static long area(Row row) {
        Rect box = box(row.node);
        return (long) box.width() * box.height();
    }

    /** The middle of a control, to tap it. Null when something in front or a button inside it would get the tap. */
    int[] middle(Row row) {
        Rect box = box(row.node);
        int x = box.centerX(), y = box.centerY();
        for (Map.Entry<Place, AccessibilityNodeInfo> other : touchable.entrySet())
            if (other.getKey() != row.place && (other.getKey().over(row.place) || other.getKey().in(row.place)) && box(other.getValue()).contains(x, y)) return null;
        return new int[]{x, y};
    }

    /** The list a scroll means that names none: the one a finger in the middle of the window would move. That is the
     *  front one, and of lists inside each other the inner one, unless it is only a small part of the outer.
     *  Without any there, the largest. An old ViewPager does not say that it goes sideways: a list as wide as it inside
     *  it, that says or shows that it goes up and down, is meant instead. ponytail: without such a list the pager still turns */
    Row list() {
        Row front = null, largest = null, strip = null;
        for (int ref : order) {
            Row row = rows.get(ref);
            if (!row.does.contains("scroll")) continue;
            if (sideways(row.node)) { if (strip == null || area(row) > area(strip)) strip = row; continue; }
            if (largest == null || area(row) > area(largest)) largest = row;
            if (box(row.node).contains(whole.centerX(), whole.centerY()) && (front == null || row.place.over(front.place)
                    || row.place.in(front.place) && area(row) >= area(front) / 2)) front = row;
        }
        Row found = front != null ? front : largest != null ? largest : strip, inner = null;
        if (found == null || sideways(found.node) || upright(found.node)) return found;
        for (int ref : order) {
            Row row = rows.get(ref);
            if (row.does.contains("scroll") && row.place != found.place && row.place.in(found.place) && !sideways(row.node) && (upright(row.node) || stacked(row.node))
                    && box(row.node).width() >= box(found.node).width() * 9 / 10
                    && (inner == null || (row.place.in(inner.place) ? !upright(inner.node) : area(row) > area(inner)))) inner = row;
        }
        return inner != null ? inner : found;
    }
}
