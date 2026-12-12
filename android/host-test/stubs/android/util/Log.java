package android.util;
public class Log {
    public static int w(String tag, String msg) { System.out.println("W/" + tag + ": " + msg); return 0; }
    public static int w(String tag, String msg, Throwable tr) { System.out.println("W/" + tag + ": " + msg + " :: " + tr); return 0; }
    public static int i(String tag, String msg) { System.out.println("I/" + tag + ": " + msg); return 0; }
    public static int e(String tag, String msg, Throwable tr) { System.out.println("E/" + tag + ": " + msg + " :: " + tr); return 0; }
}
