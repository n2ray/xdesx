// SPDX-License-Identifier: GPL-3.0-only
package com.termux.x11;

import android.graphics.Bitmap;
import android.graphics.BitmapShader;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.Paint;
import android.graphics.PixelFormat;
import android.graphics.RadialGradient;
import android.graphics.Rect;
import android.graphics.Shader;
import android.graphics.drawable.Drawable;

/** Static, tiled stipple over a soft pool of light at the centre of the phone touchpad. */
final class DesktopPadSurface extends Drawable {
    private final Paint field=new Paint(Paint.DITHER_FLAG);
    private final Paint texture=new Paint();
    private final int centre,edge;

    DesktopPadSurface(float density,boolean dark){
        centre=ClassicTheme.padCenter(dark);
        edge=ClassicTheme.padEdge(dark);
        int step=Math.max(2,Math.round(15*density));
        Bitmap tile=Bitmap.createBitmap(step,step,Bitmap.Config.ARGB_8888);
        Paint dot=new Paint(Paint.ANTI_ALIAS_FLAG);
        dot.setColor(ClassicTheme.padDot(dark));
        new Canvas(tile).drawCircle(step*.5f,step*.5f,.68f*density,dot);
        texture.setShader(new BitmapShader(tile,Shader.TileMode.REPEAT,Shader.TileMode.REPEAT));
    }
    @Override protected void onBoundsChange(Rect b){
        float radius=(float)Math.hypot(b.width(),b.height())*.52f;
        if(radius>0)field.setShader(new RadialGradient(b.exactCenterX(),b.exactCenterY(),radius,centre,edge,Shader.TileMode.CLAMP));
    }
    @Override public void draw(Canvas canvas){
        canvas.drawRect(getBounds(),field);
        canvas.drawRect(getBounds(),texture);
    }
    @Override public void setAlpha(int alpha){field.setAlpha(alpha);texture.setAlpha(alpha);invalidateSelf();}
    @Override public void setColorFilter(ColorFilter filter){field.setColorFilter(filter);texture.setColorFilter(filter);invalidateSelf();}
    @Override public int getOpacity(){return PixelFormat.TRANSLUCENT;}
}
