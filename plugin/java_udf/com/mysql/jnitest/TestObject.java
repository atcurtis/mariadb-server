package com.mysql.jnitest;

public class TestObject extends Object {
    public static final TestObject instance = new TestObject("Static");

    private Object data0;

    public TestObject() {
        this("No Args");
    }

    public TestObject(String arg0) {
        this.data0 = arg0;
    }

    public TestObject(TestObject arg0) {
        this.data0 = arg0 == null ? null : arg0.getData();
    }

    public TestObject(TestObject arg0, String arg1, String arg2) {
        this.data0 = "[" + arg0 + "] " + arg1 + " " + arg2;
    }

    public TestObject(TestObject arg0, String[] arg1, String arg2) {
        this.data0 = "[" + arg0 + "] " + asString(arg1) + " " + arg2;
    }

    public TestObject(String arg0, String arg1, String arg2, String arg3) {
        this.data0 = arg0 + " " + arg1 + " " + arg2 + " " + arg3;
    }

    public TestObject(long arg0) {
        this.data0 = Long.toString(arg0);
    }

    private final StringBuffer asString(String[] strs) {
        StringBuffer buf = new StringBuffer();
        buf.append("[");
        for (int i = 0; i < strs.length; i++) {
            if (i > 0) {
                buf.append(", ");
            }
            buf.append(strs[i]);
        }
        buf.append("]");
        return buf;
    }

    public Object getData() {
        return data0;
    }

    public void resetData() {
        setData("reset");
    }

    public void setData(String data) {
        this.data0 = data;
    }

    public void setData(int arg0, byte[] arg1) {
        this.data0 = "" + arg0 + new String(arg1);
    }

    public void setData(TestObject obj) {
        setData("[" + obj + "]");
    }

    public void setData(String[] strs) {
        setData(asString(strs).toString());
    }

    public void setData(boolean bool, String str1, String str2, TestObject obj) {
        setData(bool + " " + str1 + " " + str2 + " [" + obj + "]");
    }

    public byte[] toBytes(String byteMe) {
        return byteMe == null ? null : byteMe.getBytes();
    }

    public byte[] toBytes(int byteMe) {
        return toBytes("" + byteMe);
    }

    public int dataLength() {
        return toString().length();
    }

    public int dataLength(String chars) {
        return (chars == null) ? -1 : chars.length();
    }

    public boolean even() {
        return (toString().length() % 2) == 0;
    }

    public void copyBack(TestObject obj, String[] result, String arg) {
        result[0] = "[" + obj + "] " + arg;
    }

    public String toString() {
        new StringBuffer("").append("foo");
        if (data0 == null) {
            System.err.println("why is data null?");
        } else if (data0.equals("")) {
            System.err.println("why is data empty?");
        }
        return "" + data0;
    }
}
