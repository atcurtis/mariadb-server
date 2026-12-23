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
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.List;

import com.mysql.udf.UDFException;

/*
  The Java plugin's libraries, as its C part sees them: load_library() is
  load(), and a lookup asks has() before it asks the server about a library
  this process doesn't have.
*/
public final class Libraries {
    /* enum_psm_library_op */
    static final int CREATE = 0, OPTIMIZE = 1, DROP = 2;

    private static LibraryStore store;
    private static List<String> permittedDirs = new ArrayList<>();
    private static List<String> notes = new ArrayList<>();

    private Libraries() {}

    /*
      cacheDir is psm_cache_dir, libraryDir psm_library_dir, classPathDirs
      java_class_path_dirs: directories separated by ':'. In the server, the
      copies which a process gone left are removed now.
    */
    public static synchronized void init(String cacheDir, String libraryDir,
                                         String classPathDirs,
                                         boolean inFence) {
        store = new LibraryStore(Paths.get(cacheDir, "java"));
        if (!inFence)
            store.scan();
        List<String> dirs = new ArrayList<>();
        dirs.add(libraryDir);
        if (classPathDirs != null)
            for (String dir : classPathDirs.split(":"))
                if (!dir.isEmpty())
                    dirs.add(dir);
        permittedDirs = dirs;
    }

    /*
      The permitted directories where symbolic links lead, at each load: a
      directory may be made after the virtual machine started. One which
      isn't there permits nothing.
    */
    private static List<Path> permitted() {
        List<Path> permitted = new ArrayList<>();
        for (String dir : permittedDirs) {
            try {
                permitted.add(Paths.get(dir).toRealPath());
            } catch (IOException e) {
                /* Not there: nothing in it to permit */
            }
        }
        return permitted;
    }

    static synchronized LibraryStore store() {
        return store;
    }

    /*
      load_library(): body is the jar's full path when external, else the
      code after AS. Returns null for success, else the error.
    */
    public static synchronized String load(int op, String db, String name,
                                           boolean external, String body) {
        notes.clear();
        try {
            if (op == DROP) {
                store.drop(db, name);
                return null;
            }
            if (op == OPTIMIZE) {
                /* What a load left behind, and what others left, may go */
                try {
                    return install(external, db, name, body);
                } finally {
                    store.scan();
                }
            }
            return install(external, db, name, body);
        } catch (LibraryException e) {
            return e.getMessage();
        } catch (RuntimeException e) {
            return UDFException.describe(e);
        }
    }

    private static String install(boolean external, String db, String name,
                                  String body) throws LibraryException {
        if (!external)
            return "pom libraries are not built in";
        store.install(db, name,
                JarLibrary.closure(Paths.get(body), permitted()));
        return null;
    }

    /* The plugin stops: the copies this process holds are let go */
    public static synchronized void shutdown() {
        if (store != null)
            store.shutdown();
    }

    /* The warnings of the last load, which are then forgotten */
    public static synchronized String[] notes() {
        String[] given = notes.toArray(new String[0]);
        notes.clear();
        return given;
    }

    static synchronized void note(String text) {
        notes.add(text);
    }

    /* Whether this process has the library: else the server is asked */
    public static synchronized boolean has(String db, String name) {
        return store.current(db, name) != null;
    }
}
