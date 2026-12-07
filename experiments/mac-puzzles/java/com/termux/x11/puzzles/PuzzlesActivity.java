package com.termux.x11.puzzles;

import android.app.Activity;
import android.graphics.*;
import android.os.Bundle;
import android.view.*;
import android.widget.*;
import java.io.*;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;

/**
 * Presents guest drawing commands; all puzzle state and game input live in the
 * Mac executable.
 */
public class PuzzlesActivity extends Activity {
  private Board board;
  private LinearLayout menus;
  private final java.util.LinkedHashMap<String, PopupMenu> guestMenus = new java.util.LinkedHashMap<>();
  private void addMenuItem(String line) {
    String[] fields = line.substring(5).split("\t", 3);
    if (fields.length != 3) return;
    int id = Integer.parseInt(fields[0]);
    PopupMenu menu = guestMenus.get(fields[1]);
    if (menu == null) {
      Button button = new Button(this, null, android.R.attr.borderlessButtonStyle);
      button.setText(fields[1]);
      button.setAllCaps(false);
      menus.addView(button);
      PopupMenu popup = new PopupMenu(this, button);
      button.setOnClickListener(v -> popup.show());
      popup.setOnMenuItemClickListener(item -> { send("menu " + item.getItemId()); return true; });
      guestMenus.put(fields[1], popup);
      menu = popup;
    }
    menu.getMenu().add(0, id, 0, fields[2]);
  }
  private TextView status;
  private volatile Process child;
  private volatile boolean closed;
  private PrintWriter input;

  @Override
  public void onCreate(Bundle saved) {
    super.onCreate(saved);
    LinearLayout layout = new LinearLayout(this);
    layout.setOrientation(LinearLayout.VERTICAL);
    status = new TextView(this);
    status.setText("Opening Puzzles…");
    layout.addView(status);
    menus = new LinearLayout(this);
    layout.addView(menus);
    board = new Board();
    layout.addView(board, new LinearLayout.LayoutParams(-1, 0, 1));
    setContentView(layout);
    new Thread(this::runGuest, "puzzles-guest").start();
  }
  private synchronized void send(String command) {
    if (input != null)
      input.println(command);
  }
  private void runGuest() {
    try {
      File bundle = new File(getCacheDir(), "Puzzles.app/Contents/MacOS");
      if (!bundle.isDirectory() && !bundle.mkdirs() && !bundle.isDirectory())
        throw new IOException("Cannot create Puzzles directory");
      File executable = new File(bundle, "Puzzles");
      // Never truncate an executable that a second window may still have
      // mapped.
      File staging = File.createTempFile("Puzzles-", ".tmp", bundle);
      try {
        try (InputStream src =
                 getAssets().open("Puzzles.app/Contents/MacOS/Puzzles")) {
          Files.copy(src, staging.toPath(),
                     StandardCopyOption.REPLACE_EXISTING);
        }
        Files.move(staging.toPath(), executable.toPath(),
                   StandardCopyOption.ATOMIC_MOVE,
                   StandardCopyOption.REPLACE_EXISTING);
      } finally {
        Files.deleteIfExists(staging.toPath());
      }
      ProcessBuilder pb = new ProcessBuilder(
          new File(getApplicationInfo().nativeLibraryDir, "libpuzzles_host.so")
              .toString(),
          executable.toString());
      pb.directory(getFilesDir());
      pb.environment().put("SGT_PUZZLES_DIR", getFilesDir().toString());
      child = pb.start();
      if (closed) {
        child.destroy();
        return;
      }
      synchronized (this) {
        input = new PrintWriter(child.getOutputStream(), true);
      }
      Process running = child;
      new Thread(() -> {
        try (BufferedReader err = new BufferedReader(
                 new InputStreamReader(running.getErrorStream()))) {
          String s;
          while ((s = err.readLine()) != null)
            android.util.Log.w("MacPuzzles", s);
        } catch (IOException ignored) {
        }
      }, "puzzles-stderr").start();
      try (BufferedReader output = new BufferedReader(
               new InputStreamReader(child.getInputStream()))) {
        ArrayList<String> batch = new ArrayList<>();
        String s;
        while (!closed && (s = output.readLine()) != null) {
          if (s.startsWith("menu ")) {
            String item = s;
            runOnUiThread(() -> { if (!closed) addMenuItem(item); });
            continue;
          }
          if (s.startsWith("present ") || s.equals("frame")) {
            ArrayList<String> draw = batch;
            batch = new ArrayList<>();
            String marker = s;
            runOnUiThread(() -> {
              if (!closed)
                board.frame(draw, marker);
            });
          } else
            batch.add(s);
        }
      }
      int result = child.waitFor();
      if (!closed)
        runOnUiThread(() -> status.setText("Puzzles exited (" + result + ")"));
    } catch (Exception e) {
      runOnUiThread(() -> status.setText(e.toString()));
    }
  }
  @Override
  protected void onDestroy() {
    closed = true;
    Process p = child;
    if (p != null)
      p.destroy();
    super.onDestroy();
  }
  private class Board extends View {
    Bitmap image;
    Canvas canvas;
    Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    RectF dest = new RectF();
    Board() {
      super(PuzzlesActivity.this);
      setBackgroundColor(0xff333333);
    }
    float n(String[] a, int i) { return Float.parseFloat(a[i]); }
    void frame(ArrayList<String> lines, String marker) {
      if (marker.startsWith("present ")) {
        String[] t = marker.split(" ");
        int w = Integer.parseInt(t[1]), h = Integer.parseInt(t[2]);
        if (w <= 0 || h <= 0 || w > 4096 || h > 4096)
          throw new IllegalStateException("Invalid guest window size");
        image = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
        canvas = new Canvas(image);
        status.setText("Puzzles · Fifteen");
      }
      if (canvas == null)
        return;
      for (String line : lines) {
        String[] a = line.split(" ");
        paint.setColor(0xff000000 | Integer.parseInt(a[1], 16));
        paint.setStyle(Paint.Style.FILL);
        paint.setAntiAlias(a[0].equals("text"));
        switch (a[0]) {
        case "rect":
          canvas.drawRect(n(a, 2), n(a, 3), n(a, 2) + n(a, 4),
                          n(a, 3) + n(a, 5), paint);
          break;
        case "text":
          paint.setTextSize(n(a, 4));
          canvas.drawText(line.split(" ", 6)[5], n(a, 2), n(a, 3), paint);
          break;
        case "path":
          int count = Integer.parseInt(a[3]);
          if (count < 2)
            break;
          Path path = new Path();
          path.moveTo(n(a, 4), n(a, 5));
          for (int i = 1; i < count; i++)
            path.lineTo(n(a, 4 + i * 2), n(a, 5 + i * 2));
          if (count > 2)
            path.close();
          if (a[2].equals("0")) {
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(1);
          }
          canvas.drawPath(path, paint);
          break;
        }
      }
      invalidate();
    }
    @Override
    public void onDraw(Canvas c) {
      if (image == null)
        return;
      float scale = Math.min((float)getWidth() / image.getWidth(),
                             (float)getHeight() / image.getHeight());
      float w = image.getWidth() * scale, h = image.getHeight() * scale;
      dest.set((getWidth() - w) / 2, (getHeight() - h) / 2,
               (getWidth() + w) / 2, (getHeight() + h) / 2);
      c.drawBitmap(image, null, dest, null);
    }
    @Override
    public boolean onTouchEvent(MotionEvent e) {
      if (e.getAction() == MotionEvent.ACTION_UP && image != null &&
          dest.contains(e.getX(), e.getY())) {
        int x = (int)((e.getX() - dest.left) * image.getWidth() / dest.width());
        int y =
            (int)((e.getY() - dest.top) * image.getHeight() / dest.height());
        send("click " + x + " " + y);
      }
      return true;
    }
  }
}
