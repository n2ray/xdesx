package dev.xdesx.mcplab;

import android.graphics.Rect;
import android.view.accessibility.AccessibilityNodeInfo;
import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
import java.util.UUID;

// Only this projection crosses the device boundary. Resource names are app-version specific.
// A phone grant for a generic window is distinct from a limited search grant.
final class CompactPage {
    private static final int LIMIT = 900;
    private static final class Node {
        final AccessibilityNodeInfo info;
        final Node parent;
        final String id, text;
        final Rect box = new Rect();
        Node(AccessibilityNodeInfo info, Node parent) {
            this.info = info;
            this.parent = parent;
            String name = info.getViewIdResourceName();
            id = name == null ? "" : name.substring(name.lastIndexOf('/') + 1);
            CharSequence value = info.getText();
            if (value == null || value.length() == 0) value = info.getContentDescription();
            text = value == null ? "" : value.toString().replaceAll("\\s+", " ").trim();
            info.getBoundsInScreen(box);
        }
        Node ancestor(String resource) {
            for (Node a = parent; a != null; a = a.parent) if (a.id.equals(resource)) return a;
            return null;
        }
    }

    private static final class Action {
        final Node node;
        final String type, key;
        Action(Node node, String type, String key) {
            this.node = node;
            this.type = type;
            this.key = key;
        }
        boolean matches(Action current) {
            return type.equals(current.type) && key.equals(current.key)
                && node.id.equals(current.node.id) && node.box.equals(current.node.box)
                && node.info.equals(current.node.info);
        }
    }

    final String revision = UUID.randomUUID().toString().substring(0, 13);
    final int window;
    final String activity;
    final String pkg;
    final boolean red, generic;
    final JSONObject view = new JSONObject();
    private final List<Node> visible = new ArrayList<>();
    private final List<Action> actions = new ArrayList<>();
    private final Set<String> pageKeys = new HashSet<>();
    private int visited;

    CompactPage(AccessibilityNodeInfo root, String pkg, String activity, Set<String> seen, boolean generic) throws Exception {
        this.pkg = pkg;
        this.generic = generic;
        red = pkg.equals("com.xingin.xhs");
        window = root.getWindowId();
        this.activity = activity;
        walk(root, null, 0);
        view.put("rev", revision);
        if (generic) {
            controls();
            return;
        }
        boolean search = activity.contains("Search");
        Node list = only(red ? "cth" : "rjg");
        if (search) results();
        else if (list != null && list.info.isScrollable()) comments(list, seen);
        else detail();
        if (actions.isEmpty()) view.put("incomplete", true);
    }

    private void controls() throws Exception {
        JSONArray rows = new JSONArray();
        view.put("page", "window").put("nodes", rows);
        for (Node node : visible) {
            AccessibilityNodeInfo n = node.info;
            if (node.box.isEmpty()) continue;
            boolean enabled = n.isEnabled();
            boolean clickable = enabled && n.isClickable();
            boolean scrollable = enabled && n.isScrollable();
            boolean editable = enabled && n.isEditable() &&
                    n.getActionList().contains(AccessibilityNodeInfo.AccessibilityAction.ACTION_SET_TEXT);
            String text = node.text;
            if (text.isEmpty() && (clickable || editable)) {
                for (Node child : visible) {
                    if (child.parent == node && !child.text.isEmpty()) { text = child.text; break; }
                }
            }
            if (text.isEmpty() && !clickable && !scrollable && !editable) continue;
            if (rows.length() >= 80) { view.put("truncated", true); break; }
            String signature = node.id + "|" + text + "|" + n.isChecked() + "|" + n.isSelected();
            JSONObject row = new JSONObject().put("text", shortText(text, 120));
            if (clickable) row.put("click", offer(node, "click", signature));
            if (scrollable) row.put("scroll", offer(node, "scroll", signature));
            if (editable) row.put("input", offer(node, "input", signature));
            if (n.isCheckable()) row.put("checked", n.isChecked());
            if (!enabled) row.put("disabled", true);
            rows.put(row);
        }
        if (visited >= LIMIT) view.put("truncated", true);
        if (rows.length() == 0) view.put("incomplete", true);
    }

    private void walk(AccessibilityNodeInfo info, Node parent, int depth) {
        if (info == null || depth > 48 || ++visited > LIMIT || info.getWindowId() != window
                || !pkg.contentEquals(String.valueOf(info.getPackageName())) || info.isPassword()) return;
        Node node = new Node(info, parent);
        if (info.isVisibleToUser()) visible.add(node);
        for (int i = 0; i < info.getChildCount() && visited < LIMIT; i++)
            walk(info.getChild(i), node, depth + 1);
    }

    private Node only(String resource) {
        Node result = null;
        for (Node n : visible) if (n.id.equals(resource)) {
            if (result != null) return null;
            result = n;
        }
        return result;
    }

    private int offer(Node n, String type, String key) {
        actions.add(new Action(n, type, key));
        return actions.size();
    }

    private void scroll(Node n, String key) throws Exception {
        if (n != null && n.info.isScrollable() && n.info.isEnabled() && n.box.height() > 350)
            view.put("scroll", offer(n, "scroll", key));
    }

    private static String shortText(String s, int max) {
        String clean = s.replaceAll("@[^\\s,，]+", "@…").replaceAll("[\\p{Cntrl}]", "").trim();
        return clean.length() <= max ? clean : clean.substring(0, max) + "…";
    }

    private Node cover(Node title) {
        if (red) return title.ancestor("nik");
        Node match = null;
        for (Node n : visible) {
            int gap = n.box.top - title.box.bottom;
            if (n.id.equals("qam") && n.text.equals("视频封面") && gap >= 0 && gap < 100) {
                if (match != null) return null;
                match = n;
            }
        }
        return match;
    }

    private void results() throws Exception {
        view.put("page", "results");
        Node search = only(red ? "jn_" : "et_search_kw");
        if (search != null) view.put("query", shortText(search.text, 64));
        JSONArray cards = new JSONArray();
        StringBuilder key = new StringBuilder();
        for (Node title : visible) {
            if (!title.id.equals(red ? "noteTitle" : "tv_desc") || title.text.isEmpty()) continue;
            Node button = cover(title);
            if (button == null || !button.info.isClickable() || !button.info.isVisibleToUser()
                    || !button.info.isEnabled()) continue;
            String date = "";
            for (Node n : visible) {
                if (red && n.id.equals("h5p") && n.ancestor("nik") == button) date = n.text;
                if (!red && n.id.equals("3_p") && Math.abs(n.box.bottom - title.box.top) < 70) date = n.text;
            }
            String signature = title.text + "|" + date;
            key.append(signature);
            cards.put(new JSONArray().put(offer(button, "open", signature))
                .put(shortText(title.text, 78)).put(shortText(date, 12)));
            if (cards.length() == 8) break;
        }
        view.put("open", cards);
        scroll(only(red ? "jmx" : "ca"), key.toString());
    }

    private void detail() throws Exception {
        view.put("page", "detail");
        Node button = null;
        String title = "";
        for (Node n : visible) {
            if (n.id.equals(red ? "noteContentText" : "desc")) title = n.text;
            if (n.info.isClickable() && n.text.matches("评论 *[0-9]+(，按钮)?")
                    && (red ? n.box.top > 1600 : n.id.equals("e4e"))) {
                if (button != null) return;
                button = n;
            }
        }
        if (title.isEmpty()) return;
        view.put("title", shortText(title, 72));
        if (button != null) {
            String count = button.text.replaceAll("\\D", "");
            view.put("count", count);
            // On an empty thread the same control can focus the reply composer.
            if (!"0".equals(count)) view.put("comments", offer(button, "comments", title));
        }
    }

    boolean canGoBack(CompactPage current) {
        if (generic) return current.generic && window == current.window && activity.equals(current.activity);
        return window == current.window && activity.equals(current.activity)
                && "detail".equals(view.optString("page")) && "detail".equals(current.view.optString("page"))
                && !view.optString("title").isEmpty()
                && view.optString("title").equals(current.view.optString("title"));
    }

    private void comments(Node list, Set<String> seen) throws Exception {
        view.put("page", "comments");
        JSONArray added = new JSONArray(), expand = new JSONArray();
        StringBuilder key = new StringBuilder();
        boolean end = false;
        for (Node n : visible) {
            if (n.id.equals(red ? "title" : "e25") && n.text.matches("评论 *[0-9]+"))
                view.put("count", n.text.replaceAll("\\D", ""));
            if (n.ancestor(list.id) != list) continue;
            if (n.text.equals("暂时没有更多了") || n.text.equals("- 到底了 -")) end = true;
            if (n.id.equals("4ky") && n.text.matches("展开([0-9]+条回复|更多).*") && n.parent != null
                    && n.parent.id.equals("qqa") && n.parent.info.isClickable() && n.box.height() > 9) {
                expand.put(offer(n.parent, "expand", key.toString() + n.text));
            }
            if (!n.id.equals(red ? "izf" : "fkb")) continue;
            String author = "", body = "";
            boolean creator = false, voice = false;
            for (Node part : visible) {
                if (part.ancestor(n.id) != n) continue;
                if (part.id.equals(red ? "q7l" : "content")) body = part.text;
                if (part.id.equals(red ? "qt0" : "title")) author = part.text;
                if (part.id.equals("rj6")) voice = true;
                if (part.text.equals("作者")) creator = true;
            }
            String identity;
            if (red) {
                if (body.isEmpty() && !voice) continue;
                identity = author + "|" + body + "|" + voice;
            } else {
                if (n.text.isEmpty()) continue;
                identity = n.text;
                // The row description survives clipping when the text child is outside the viewport.
                String[] fields = n.text.split(",", -1);
                int start = 1, stop = fields.length - 4;
                if (stop > start && fields[start].equals("作者")) creator = true;
                if (stop > start && (creator || fields[start].equals("粉丝"))) start++;
                if (stop > start + 1 && fields[start].startsWith("回复")) start++;
                if (body.isEmpty() && stop > start && fields[stop].matches("[0-9]{2}-[0-9]{2}"))
                    body = String.join(",", java.util.Arrays.copyOfRange(fields, start, stop));
            }
            key.append(identity).append('\n');
            if (!pageKeys.add(identity) || seen.contains(identity)) continue;
            String text = shortText(body.replaceAll("\\[[^\\]]{1,15}\\]", ""), 180);
            if (!creator && !text.isEmpty()) added.put(text);
        }
        if (expand.length() > 0) view.put("expand", expand);
        scroll(list, key.toString());
        int count = 0;
        for (String id : pageKeys) if (!seen.contains(id)) count++;
        view.put("newRows", count).put("total", seen.size() + count).put("texts", added).put("end", end);
    }

    void commit(Set<String> seen) { seen.addAll(pageKeys); }

    boolean act(CompactPage current, String op, int ref, String input) {
        if (window != current.window || !activity.equals(current.activity) || ref < 1 || ref > actions.size()) return false;
        Action previous = actions.get(ref - 1);
        boolean scroll = op.equals("next") || op.equals("prev");
        boolean edit = op.equals("input");
        if (scroll != previous.type.equals("scroll") || edit != previous.type.equals("input")
                || (!edit && !scroll && !op.equals("click"))) return false;
        for (Action action : current.actions) {
            if (!previous.matches(action)) continue;
            AccessibilityNodeInfo n = action.node.info;
            if (!n.refresh() || !n.isVisibleToUser() || !n.isEnabled() || n.isPassword()
                    || n.getWindowId() != window || !pkg.equals(String.valueOf(n.getPackageName()))) return false;
            Rect bounds = new Rect();
            n.getBoundsInScreen(bounds);
            if (!bounds.equals(action.node.box)) return false;
            if (edit) {
                if (!generic || !n.isEditable() || input.length() > 256) return false;
                android.os.Bundle args = new android.os.Bundle();
                args.putCharSequence(AccessibilityNodeInfo.ACTION_ARGUMENT_SET_TEXT_CHARSEQUENCE, input);
                return n.performAction(AccessibilityNodeInfo.ACTION_SET_TEXT, args);
            }
            return n.performAction(!scroll ? AccessibilityNodeInfo.ACTION_CLICK :
                op.equals("next") ? AccessibilityNodeInfo.ACTION_SCROLL_FORWARD : AccessibilityNodeInfo.ACTION_SCROLL_BACKWARD);
        }
        return false;
    }
}
