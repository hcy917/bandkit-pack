package io.github.hcy917.cardstudio;

import android.app.Activity;
import android.content.*;
import android.graphics.*;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.view.*;
import android.widget.*;
import java.io.*;
import java.util.*;
import java.util.concurrent.*;

public final class MainActivity extends Activity {
    static final int INK=0xff143e36, MUTED=0xff52746b, PAPER=0xfff3f6ef, LIME=0xffc6f58a;
    static final int OPEN=1, SAVE=2;
    final ArrayList<String> keys=new ArrayList<>(), labels=new ArrayList<>();
    final Map<String,byte[]> files=new LinkedHashMap<>();
    final ExecutorService io=Executors.newSingleThreadExecutor();
    LinearLayout body, tiles;
    TextView count;
    EditText name;
    Spinner slot;
    Button export;
    Crop crop;
    String pendingName;
    Map<String,byte[]> pending;

    int dp(int n){return Math.round(n*getResources().getDisplayMetrics().density);}
    GradientDrawable box(int color,int radius){
        GradientDrawable bg=new GradientDrawable();bg.setColor(color);bg.setCornerRadius(dp(radius));return bg;
    }
    void put(View v,int height,int margin){
        LinearLayout.LayoutParams lp=new LinearLayout.LayoutParams(-1,height<0?height:dp(height));
        lp.topMargin=dp(margin);body.addView(v,lp);
    }
    TextView text(String s,int size,int color,boolean bold){
        TextView t=new TextView(this);t.setText(s);t.setTextSize(size);t.setTextColor(color);
        if(bold)t.setTypeface(Typeface.DEFAULT_BOLD);return t;
    }
    Button action(String title,int bg,View.OnClickListener click){
        Button b=new Button(this);b.setText(title);b.setAllCaps(false);b.setTextSize(15);
        b.setTextColor(bg==INK?Color.WHITE:INK);b.setBackground(box(bg,15));b.setOnClickListener(click);return b;
    }
    void note(String s){Toast.makeText(this,s,Toast.LENGTH_LONG).show();}
    @Override public void onCreate(Bundle state){
        super.onCreate(state);
        try(BufferedReader in=new BufferedReader(new InputStreamReader(getAssets().open("cards.txt"),"UTF-8"))){
            String line;while((line=in.readLine())!=null){String[] f=line.split("\"");keys.add(f[1]);labels.add(f[3]);}
        }catch(IOException e){throw new IllegalStateException(e);}
        ScrollView scroll=new ScrollView(this);scroll.setBackgroundColor(PAPER);
        scroll.setOnApplyWindowInsetsListener((v,w)->{v.setPadding(w.getSystemWindowInsetLeft(),w.getSystemWindowInsetTop(),w.getSystemWindowInsetRight(),w.getSystemWindowInsetBottom());return w;});
        getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR|View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR);
        getWindow().setStatusBarColor(PAPER);getWindow().setNavigationBarColor(PAPER);
        body=new LinearLayout(this);body.setOrientation(LinearLayout.VERTICAL);body.setPadding(dp(20),dp(20),dp(20),dp(32));scroll.addView(body);setContentView(scroll);
        put(text("BANDKIT    /    REDMI WATCH 6     •     043",12,MUTED,true),-2,0);
        put(text("卡面工坊",31,INK,true),-2,5);
        put(text("拖动取景 · 双指缩放 · 输出 368 × 226",14,MUTED,false),-2,5);
        crop=new Crop();put(crop,-2,18);
        LinearLayout tools=new LinearLayout(this);put(tools,45,12);
        Button[] buttons={action("选择图片",LIME,v->pick()),action("旋转 90°",Color.WHITE,v->crop.rotate()),action("居中",Color.WHITE,v->crop.reset())};
        for(Button b:buttons){LinearLayout.LayoutParams p=new LinearLayout.LayoutParams(0,-1,1);if(b!=buttons[0])p.leftMargin=dp(8);tools.addView(b,p);}
        put(text("选择要替换的卡位",15,INK,true),-2,20);
        slot=new Spinner(this);ArrayAdapter<String> adapter=new ArrayAdapter<>(this,android.R.layout.simple_spinner_item,labels);
        adapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);slot.setAdapter(adapter);put(slot,48,2);
        put(action("保存裁切到所选卡位",INK,v->saveCrop()),50,3);
        count=text("",16,INK,true);put(count,-2,22);
        HorizontalScrollView strip=new HorizontalScrollView(this);tiles=new LinearLayout(this);strip.addView(tiles);put(strip,-2,10);
        name=new EditText(this);name.setHint("资源包名称");name.setText("我的卡面");name.setSingleLine();name.setTextColor(INK);name.setTextSize(16);name.setPadding(dp(16),0,dp(16),0);name.setBackground(box(Color.WHITE,14));put(name,50,14);
        export=action("导出 .bpack",LIME,v->save());put(export,52,12);
        put(text("仅导出已保存的卡位。用 AstroBox 的 BandKit 助手导入，未选卡位保留原图。",13,MUTED,false),-2,12);
        refresh();
    }
    void pick(){startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("image/*"),OPEN);}
    void saveCrop(){
        if(crop.image==null){pick();return;}
        int i=slot.getSelectedItemPosition();String key=keys.get(i);
        Bitmap bmp=Bitmap.createBitmap(Bpack.W,Bpack.H,Bitmap.Config.ARGB_8888);
        Canvas c=new Canvas(bmp);c.drawColor(Color.BLACK);crop.paintImage(c);
        int[] pixels=new int[Bpack.W*Bpack.H];bmp.getPixels(pixels,0,Bpack.W,0,0,Bpack.W,Bpack.H);
        files.put(key,Bpack.encode(pixels));refresh();note("已保存："+labels.get(i));
    }
    void refresh(){
        count.setText("已保存   "+files.size()+" / "+keys.size());tiles.removeAllViews();
        export.setEnabled(!files.isEmpty());export.setAlpha(files.isEmpty()?.45f:1f);
        for(String key:files.keySet()){
            int i=keys.indexOf(key);byte[] data=files.get(key);
            int[] px=new int[Bpack.W*Bpack.H];
            for(int k=0;k<px.length;k++){
                int p=12+4*(data[1036+k]&255);
                px[k]=Color.argb(data[p+3]&255,data[p+2]&255,data[p+1]&255,data[p]&255);
            }
            LinearLayout tile=new LinearLayout(this);tile.setOrientation(LinearLayout.VERTICAL);tile.setPadding(0,0,dp(10),0);
            ImageView pic=new ImageView(this);pic.setImageBitmap(Bitmap.createBitmap(px,Bpack.W,Bpack.H,Bitmap.Config.ARGB_8888));
            tile.addView(pic,dp(128),dp(79));TextView label=text(labels.get(i)+"  ×",14,INK,true);label.setGravity(Gravity.CENTER);tile.addView(label,dp(128),dp(40));
            pic.setOnClickListener(v->slot.setSelection(i));label.setOnClickListener(v->{files.remove(key);refresh();});tiles.addView(tile);
        }
    }
    void save(){
        pendingName=name.getText().toString().trim();
        if(pendingName.isEmpty()||pendingName.getBytes(java.nio.charset.StandardCharsets.UTF_8).length>27||pendingName.matches("(?s).*[\\p{Cntrl}|/\\\\].*")){note("请使用 1–9 个汉字或 27 字节以内的包名，不含斜杠或竖线");return;}
        pending=new LinkedHashMap<>(files);
        startActivityForResult(new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("application/octet-stream").putExtra(Intent.EXTRA_TITLE,pendingName+".bpack"),SAVE);
    }
    @Override protected void onActivityResult(int req,int result,Intent data){
        super.onActivityResult(req,result,data);if(result!=RESULT_OK||data==null||data.getData()==null)return;
        Uri uri=data.getData();String title=pendingName;Map<String,byte[]> items=pending;
        io.execute(()->{
            try{
                if(req==OPEN){
                    Bitmap bmp=ImageDecoder.decodeBitmap(ImageDecoder.createSource(getContentResolver(),uri),(decoder,info,src)->{
                        int edge=Math.max(info.getSize().getWidth(),info.getSize().getHeight());
                        decoder.setTargetSampleSize(Math.max(1,(edge+3071)/3072));decoder.setAllocator(ImageDecoder.ALLOCATOR_SOFTWARE);
                    });
                    runOnUiThread(()->{crop.image=bmp;crop.reset();});
                }else if(req==SAVE){
                    if(items==null)throw new IOException("请重新选择卡面");
                    try(OutputStream out=getContentResolver().openOutputStream(uri,"wt")){
                        if(out==null)throw new IOException("无法写入");Bpack.write(out,title,items);
                    }
                    runOnUiThread(()->note("已导出 "+items.size()+" 张卡面，使用 BandKit 助手导入"));
                }
            }catch(Exception ex){runOnUiThread(()->note("操作失败："+ex.getMessage()));}
        });
    }
    @Override protected void onDestroy(){io.shutdown();super.onDestroy();}

    final class Crop extends View {
        Bitmap image;float scale,x,y,lastX,lastY,dist;int fingers;
        final Paint paint=new Paint(Paint.ANTI_ALIAS_FLAG|Paint.FILTER_BITMAP_FLAG);
        Crop(){super(MainActivity.this);setContentDescription("卡面裁切区，点击选图，拖动或双指缩放");setOnClickListener(v->pick());}
        float min(){return Math.max((float)Bpack.W/image.getWidth(),(float)Bpack.H/image.getHeight());}
        void reset(){if(image==null)return;scale=min();x=(Bpack.W-image.getWidth()*scale)/2;y=(Bpack.H-image.getHeight()*scale)/2;invalidate();}
        void rotate(){if(image==null)return;Matrix m=new Matrix();m.setRotate(90);image=Bitmap.createBitmap(image,0,0,image.getWidth(),image.getHeight(),m,true);reset();}
        @Override protected void onMeasure(int w,int h){int width=MeasureSpec.getSize(w);setMeasuredDimension(width,Math.round(width*(float)Bpack.H/Bpack.W));}
        void paintImage(Canvas c){c.save();c.translate(x,y);c.scale(scale,scale);c.drawBitmap(image,null,new Rect(0,0,image.getWidth(),image.getHeight()),paint);c.restore();}
        @Override protected void onDraw(Canvas c){
            c.scale(getWidth()/(float)Bpack.W,getHeight()/(float)Bpack.H);
            Path mask=new Path();mask.addRoundRect(new RectF(0,0,Bpack.W,Bpack.H),16,16,Path.Direction.CW);c.clipPath(mask);
            c.drawColor(INK);
            if(image==null){
                paint.setColor(0xff23594d);c.drawCircle(318,18,132,paint);paint.setColor(0xff296859);c.drawCircle(42,245,95,paint);
                paint.setTextAlign(Paint.Align.CENTER);paint.setTextSize(38);paint.setColor(LIME);c.drawText("+",184,102,paint);
                paint.setColor(Color.WHITE);paint.setTextSize(17);c.drawText("从相册选择一张图",184,137,paint);
            }else{paintImage(c);if(fingers>0){paint.setColor(0x90ffffff);for(int i=1;i<3;i++){float a=i*Bpack.W/3f,b=i*Bpack.H/3f;c.drawLine(a,0,a,Bpack.H,paint);c.drawLine(0,b,Bpack.W,b,paint);}}}
        }
        @Override public boolean onTouchEvent(MotionEvent e){
            if(image==null)return super.onTouchEvent(e);
            int a=e.getActionMasked();boolean end=a==MotionEvent.ACTION_UP||a==MotionEvent.ACTION_CANCEL;
            getParent().requestDisallowInterceptTouchEvent(!end);
            if(end||a==MotionEvent.ACTION_POINTER_UP){fingers=0;invalidate();return true;}
            int n=Math.min(2,e.getPointerCount());float f=Bpack.W/(float)getWidth();
            float cx=(e.getX()+e.getX(n-1))*f/2,cy=(e.getY()+e.getY(n-1))*f/2;
            float d=(float)Math.hypot(e.getX()-e.getX(n-1),e.getY()-e.getY(n-1));
            if(a==MotionEvent.ACTION_MOVE && n==fingers){
                float next=n==2&&dist>1?Math.max(min(),Math.min(min()*8,scale*d/dist)):scale;
                x=Math.min(0,Math.max(Bpack.W-image.getWidth()*next,cx-(lastX-x)*next/scale));
                y=Math.min(0,Math.max(Bpack.H-image.getHeight()*next,cy-(lastY-y)*next/scale));scale=next;
            }
            fingers=n;lastX=cx;lastY=cy;dist=d;invalidate();return true;
        }
    }
}
