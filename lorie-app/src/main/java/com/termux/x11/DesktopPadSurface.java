// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.graphics.Bitmap;
import android.graphics.BitmapShader;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.Paint;
import android.graphics.PixelFormat;
import android.graphics.Shader;
import android.graphics.drawable.Drawable;

/** Bake the opaque surface and dot into one tile. No gradient or second fill on redraw. */
final class DesktopPadSurface extends Drawable {
    private final Paint texture=new Paint();
    DesktopPadSurface(float density,boolean dark){
        int step=Math.max(2,Math.round(15*density));
        Bitmap tile=Bitmap.createBitmap(step,step,Bitmap.Config.ARGB_8888);
        tile.eraseColor(ClassicTheme.padCenter(dark));
        Paint dot=new Paint(Paint.ANTI_ALIAS_FLAG);
        dot.setColor(ClassicTheme.padDot(dark));
        new Canvas(tile).drawCircle(step*.5f,step*.5f,.68f*density,dot);
        texture.setShader(new BitmapShader(tile,Shader.TileMode.REPEAT,Shader.TileMode.REPEAT));
    }
    @Override public void draw(Canvas canvas){
        canvas.drawRect(getBounds(),texture);
    }
    @Override public void setAlpha(int alpha){texture.setAlpha(alpha);invalidateSelf();}
    @Override public void setColorFilter(ColorFilter filter){texture.setColorFilter(filter);invalidateSelf();}
    @Override public int getOpacity(){return PixelFormat.TRANSLUCENT;}
}
