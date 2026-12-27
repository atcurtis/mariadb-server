/*
  Copyright (c) 2007-2026 Antony T Curtis

  This program is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation; version 2 of the License.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program; if not, write to the Free Software
  Foundation, Inc., 31 Milk Street, # 960789, Boston, MA 02196 USA
*/
package org.mariadb.psm.library;

import java.io.IOException;
import java.net.MalformedURLException;
import java.net.URL;
import java.net.URLClassLoader;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.HashSet;
import java.util.IdentityHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;

import com.mysql.udf.UDFModule;

/*
  The class loaders of the routines which use libraries: one for each USING
  list, in its order, as (a, b) and (b, a) find a class in different jars.
  The routines with one list share the loader while their libraries stay
  the same copies; a load of one of them makes the next acquire build a
  new loader, and the old one is closed when the last routine using it is
  released. A loader holds its copies in the store until it is closed, as
  it reads their jars as long as it lives.
*/
public final class LibraryLoaders {
    private static final class Entry {
        final List<String> keys;
        final String[] copies;
        final URLClassLoader loader;
        int count;

        Entry(List<String> keys, String[] copies, URLClassLoader loader) {
            this.keys = keys;
            this.copies = copies;
            this.loader = loader;
        }
    }

    /* The loader for each list, and every loader not yet closed */
    private static final Map<List<String>, Entry> current = new HashMap<>();
    private static final Map<ClassLoader, Entry> open = new IdentityHashMap<>();

    private LibraryLoaders() {}

    /*
      A loader for the libraries, each key db + "\0" + name + "\0" + version,
      which release() gives back
    */
    public static synchronized ClassLoader acquire(String[] keys)
            throws LibraryException {
        LibraryStore store = Libraries.store();
        List<String> list = new ArrayList<>();
        String[] copies = new String[keys.length];
        try {
            for (int i = 0; i < keys.length; i++) {
                String[] parts = split(keys[i]);
                /* A new version replaces the list's loader: it has a new copy */
                list.add(parts[0] + "\0" + parts[1]);
                copies[i] = store.hold(parts[0], parts[1], parts[2]);
                if (copies[i] == null)
                    throw new LibraryException("LIBRARY " + parts[0] + "."
                            + parts[1] + " is not loaded");
            }
            Entry entry = current.get(list);
            if (entry == null || !Arrays.equals(entry.copies, copies)) {
                if (entry != null && entry.count == 0)
                    close(entry);
                entry = new Entry(list, copies,
                        new URLClassLoader(urls(store, copies),
                                UDFModule.class.getClassLoader()));
                current.put(list, entry);
                open.put(entry.loader, entry);
                copies = null;
            }
            entry.count++;
            return entry.loader;
        } finally {
            /* Not kept by a new loader: the one there holds them already */
            if (copies != null)
                for (String copy : copies)
                    if (copy != null)
                        store.release(copy);
        }
    }

    /* A loader acquire() didn't give is left alone */
    public static synchronized void release(ClassLoader loader) {
        Entry entry = open.get(loader);
        if (entry == null)
            return;
        if (--entry.count == 0 && current.get(entry.keys) != entry)
            close(entry);
    }

    private static void close(Entry entry) {
        open.remove(entry.loader);
        if (current.get(entry.keys) == entry)
            current.remove(entry.keys);
        try {
            entry.loader.close();
        } catch (IOException e) {
            /* Its jars are no longer used either way */
        }
        for (String copy : entry.copies)
            Libraries.store().release(copy);
    }

    static String[] split(String key) {
        return key.split("\0", 3);
    }

    /*
      The jars of the libraries' copies in order. A jar which a library
      before has is left out: in a copy it is NNN-<the jar's own name>.
    */
    private static URL[] urls(LibraryStore store, String[] copies)
            throws LibraryException {
        List<URL> urls = new ArrayList<>();
        Set<String> seen = new HashSet<>();
        for (String copy : copies) {
            for (Path jar : store.jars(copy)) {
                String name = jar.getFileName().toString();
                if (!seen.add(name.substring(name.indexOf('-') + 1)))
                    continue;
                try {
                    urls.add(jar.toUri().toURL());
                } catch (MalformedURLException e) {
                    throw new LibraryException("can not use the jar " + jar
                            + ": " + e);
                }
            }
        }
        return urls.toArray(new URL[0]);
    }
}
