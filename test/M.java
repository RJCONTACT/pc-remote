import in.rishik.pcremote.*;
import java.util.*;
/** Plays the phone against the Mac app: java M <code> <probe>. Uses the phone's real connection code. */
public class M {
  static final List<String> log = Collections.synchronizedList(new ArrayList<String>());
  static String[] info; static String probe; static int bad;
  static final Link.Events ev = new Link.Events(){
    public void onStatus(String s){ log.add(s); } public void onInfo(String[] p){ info = p; }
    public void onAddress(String ip){} public void onField(int k){ log.add("field" + k); } public void onMore(String[] p){} };
  static void ok(String what, boolean yes, Object got){ System.out.println((yes ? "ok   " : "FAIL ") + what + " (" + got + ")"); if (!yes) bad++; }
  static boolean until(String s, int ms) throws Exception { for (; ms > 0 && !log.contains(s); ms -= 50) Thread.sleep(50); return log.contains(s); }
  static String run(String... c) throws Exception { Scanner s = new Scanner(new ProcessBuilder(c).start().getInputStream(), "UTF-8").useDelimiter("\\A"); return s.hasNext() ? s.next().trim() : ""; }
  static int[] pos() throws Exception { Thread.sleep(250); String[] f = run(probe).split(" "); return new int[]{Integer.parseInt(f[0]), Integer.parseInt(f[1])}; }
  static void at(String what, int x, int y) throws Exception { int[] p = pos(); ok(what, Math.abs(p[0]-x) <= 2 && Math.abs(p[1]-y) <= 2, p[0]+","+p[1]+" want "+x+","+y); }
  public static void main(String[] a) throws Exception {
    probe = a[1];
    List<String[]> l = Link.discover(null, 1500); ok("found on the network", l.size() == 1, l.size());
    String id = l.isEmpty() ? "" : l.get(0)[0];
    Link k = new Link(ev, null);
    k.start("", "127.0.0.1", "AAAAAAAA"); ok("wrong code refused", until("badcode", 9000), log); log.clear();
    k.start("", "127.0.0.1", a[0]); ok("right code connects", until("connected", 9000), log); Thread.sleep(400);
    ok("says it is a Mac", info != null && Integer.parseInt(info[1]) >= 10, info == null ? "no info" : info[1]);
    ok("allowed to control", info[1].equals("10"), info[1]);
    String[] wh = info[2].split(","); int w = Integer.parseInt(wh[0]), h = Integer.parseInt(wh[1]);
    k.point(0, 0, 0); at("centre", w/2, h/2); k.point(1, -1, 0); at("left edge", 0, h/2); k.point(0, 1, 1); at("corner", w-1, h-1);
    k.point(0, 0, 0); k.move(-30, -20); at("relative", w/2-30, h/2-20);
    log.clear(); k.point(0, 0, 0); k.button(0, true); k.button(0, false);
    ok("clicking a text box is noticed", until("field1", 4000), log);
    String t = "Hello नमस्ते 😀 ₹5x"; k.text(t); k.backspace(1); Thread.sleep(1500);
    String got = run(probe, "text"); ok("typing", got.equals("Hello नमस्ते 😀 ₹5"), got);
    k.key(14); k.text("two words"); Thread.sleep(700); got = run(probe, "text"); ok("select all, then replace", got.equals("two words"), got);
    k.key(14); k.key(15); k.key(3); k.key(16); Thread.sleep(700); got = run(probe, "text"); ok("copy and paste", got.equals("two wordstwo words"), got);
    k.key(17); Thread.sleep(500); got = run(probe, "text"); ok("undo", got.equals("two words"), got);
    k.button(0, true); k.point(0, .2, 0); Thread.sleep(200);
    Link k2 = new Link(ev, null); log.clear(); k2.start(id, "127.0.0.1", a[0]); ok("a second phone takes over", until("connected", 9000) && until("taken", 3000), log);
    for (int i = 0; i < 3000; i++) k2.point(0, Math.sin(i/50.0), 0); Thread.sleep(400); k2.point(0, .5, 0); at("after 3000 quick moves", w*3/4, h/2);
    k2.stop(); Thread.sleep(500);
    System.out.println(bad == 0 ? "ALL PASSED" : bad + " FAILED"); System.exit(bad == 0 ? 0 : 1);
  }
}
