import in.rishik.pcremote.*;
import java.util.*;
public class T {
  static List<String> log = Collections.synchronizedList(new ArrayList<String>());
  static Link.Events ev = new Link.Events(){
    public void onStatus(String s){ System.out.println("status "+s); log.add(s);} 
    public void onInfo(String[] p){ log.add("info"); if(log.indexOf("info")==log.size()-1) System.out.println("info "+Arrays.toString(p)); }
    public void onAddress(String ip){ System.out.println("addr "+ip);} 
    public void onField(int k){ System.out.println("field "+k);} public void onMore(String[] p){} };
  static void until(String s) throws Exception { for(int i=0;i<100&&!log.contains(s);i++) Thread.sleep(100); if(!log.contains(s)) System.out.println("TIMEOUT "+s); }
  static float[] mat(double yaw,double pitch){ // phone pointing yaw (deg, + = right/clockwise) and pitch up
    double a=Math.toRadians(yaw),b=Math.toRadians(pitch);
    double[] f={Math.sin(a)*Math.cos(b),Math.cos(a)*Math.cos(b),Math.sin(b)}, r={Math.cos(a),-Math.sin(a),0};
    double[] u={r[1]*f[2]-r[2]*f[1],r[2]*f[0]-r[0]*f[2],r[0]*f[1]-r[1]*f[0]};
    return new float[]{(float)r[0],(float)f[0],(float)u[0],(float)r[1],(float)f[1],(float)u[1],(float)r[2],(float)f[2],(float)u[2]}; }
  public static void main(String[] a) throws Exception {
    Pointer p=new Pointer(); p.speed(5); p.area(3840,1080); long t=1000000000L;
    p.update(mat(0,20),t);
    for(int i=0;i<200;i++) p.update(mat(9.5,20),t+=10000000L); System.out.printf("aim 9.5 right: x=%.2f y=%.2f (want .50 0)%n",p.x,p.y);
    for(int i=0;i<200;i++) p.update(mat(0,23),t+=10000000L); System.out.printf("aim 3 up: x=%.2f y=%.2f (want 0 -.16)%n",p.x,p.y);
    for(int i=0;i<200;i++) p.update(mat(60,20),t+=10000000L); System.out.printf("overshoot: x=%.2f%n",p.x);
    for(int i=0;i<200;i++) p.update(mat(50,20),t+=10000000L); System.out.printf("turn back 10: x=%.2f (want ~.5)%n",p.x);
    double x0=p.x; p.press(); for(int i=0;i<20;i++) p.update(mat(50+(i%2)*.4,20.3),t+=10000000L); p.release(); for(int i=0;i<30;i++) p.update(mat(50,20.2),t+=10000000L); System.out.printf("click wobble moved x by %.4f%n",Math.abs(p.x-x0));
    p.press(); for(int i=0;i<150;i++) p.update(mat(45,20),t+=10000000L); System.out.printf("drag moved x by %.2f%n",p.x-x0); p.release();
    List<String[]> l=Link.discover(null,1500); for(String[] f:l) System.out.println("found "+Arrays.toString(f));
    String id=l.isEmpty()?"":l.get(0)[0], ip=l.isEmpty()?"127.0.0.1":l.get(0)[2];
    Link k=new Link(ev,null);
    k.start(id,ip,"AAAAAAAA"); until("badcode"); log.clear();
    k.start(id,"10.255.255.1",a[0]); until("connected"); Thread.sleep(300);
    k.point(0,0,0); Thread.sleep(200); pos("centre all"); k.point(1,-1,0); Thread.sleep(200); pos("left edge"); k.point(0,1,1); Thread.sleep(200); pos("corner");
    k.move(-30,-20); Thread.sleep(200); pos("relative -30,-20");
    k.point(0,-0.3,-0.3); k.button(0,true); k.button(0,false); Thread.sleep(1500);
    k.text("Hello नमस्ते 😀 ₹5x"); k.backspace(1); k.key(0); Thread.sleep(1500);
    k.button(0,true); Thread.sleep(200);
    Link k2=new Link(ev,null); log.clear(); k2.start(id,ip,a[0]); until("connected"); Thread.sleep(4000); System.out.println("takeover, 4s later: "+log);
    for(int i=0;i<3000;i++) k2.point(0,Math.sin(i/50.0),0); Thread.sleep(300); k2.point(0,0.5,0); Thread.sleep(300); pos("after burst .5");
    k2.stop(); System.exit(0);
  }
  static void pos(String s) throws Exception { Process q=new ProcessBuilder("sh","-c","DISPLAY=:9 xdotool getmouselocation 2>/dev/null | cut -d' ' -f1,2").start(); System.out.println(s+": "+new Scanner(q.getInputStream()).nextLine()); }
}
