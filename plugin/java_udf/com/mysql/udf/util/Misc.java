package com.mysql.udf.util;

import java.util.Collection;
import java.util.Map;

public class Misc {

    public static String arrayToString(Object[] objs) {
        if (objs == null) {
            return null;
        }
        // Arrays.asList(args).toString();
        StringBuffer buf = new StringBuffer();
        buf.append("[");
        for (int i = 0; i < objs.length; i++) {
            Object object = objs[i];
            if (object instanceof Object[]) {
                buf.append(arrayToString((Object[]) object));
            } else if (object instanceof Collection) {
                buf.append(collectionToString((Collection) object));
            } else if (object instanceof Map) {
                buf.append(mapToString((Map) object));
            } else if (object instanceof Map.Entry) {
                Map.Entry entry = (Map.Entry) object;
                buf.append(entry.getKey());
                buf.append('=');
                buf.append(entry.getValue());
            } else {
                buf.append(object);
            }
            buf.append(", ");
        }
        return buf.substring(0, buf.length() - 2) + "]";
    }

    public static String collectionToString(Collection collection) {
        if (collection == null) {
            return null;
        }
        return arrayToString(collection.toArray());
    }

    public static String mapToString(Map map) {
        if (map == null) {
            return null;
        }
        return collectionToString(map.entrySet());
    }
}
