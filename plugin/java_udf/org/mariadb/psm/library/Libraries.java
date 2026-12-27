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
import java.net.URISyntaxException;
import java.net.URL;
import java.net.URLClassLoader;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.Collections;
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

    static final String NO_MAVEN = "pom libraries need the Maven Resolver "
            + "packages (libmaven-resolver-java, libmaven3-core-java, "
            + "libwagon-http-java)";
    /* The distribution's Maven artifacts, which a pom's resolution uses */
    static final Path SYSTEM_REPOSITORY = Paths.get("/usr/share/maven-repo");

    /* Read without the lock, so that a lookup doesn't wait for a load */
    private static volatile LibraryStore store;
    private static PomResolver resolver;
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

    static LibraryStore store() {
        return store;
    }

    /*
      MavenPomResolver, from java_udf_maven.jar beside java_udf.jar and the
      packaged jars java_udf_maven.classpath lists, loaded at the first pom.
      -Dpsm.java.maven=off hides it, for the test of its absence.
    */
    private static PomResolver resolver() throws LibraryException {
        if (resolver != null)
            return resolver;
        if ("off".equals(System.getProperty("psm.java.maven")))
            throw new LibraryException(NO_MAVEN);
        try {
            Path dir = Paths.get(Libraries.class.getProtectionDomain()
                    .getCodeSource().getLocation().toURI()).getParent();
            Path jar = dir.resolve("java_udf_maven.jar");
            Path list = dir.resolve("java_udf_maven.classpath");
            if (!Files.isRegularFile(jar) || !Files.isRegularFile(list))
                throw new LibraryException(NO_MAVEN);
            List<URL> urls = new ArrayList<>();
            urls.add(jar.toUri().toURL());
            for (String line : Files.readAllLines(list, StandardCharsets.UTF_8)) {
                if (line.trim().isEmpty())
                    continue;
                Path p = Paths.get(line.trim());
                if (!Files.isRegularFile(p))
                    throw new LibraryException(NO_MAVEN + ": " + p
                            + " is missing");
                urls.add(p.toUri().toURL());
            }
            ClassLoader loader = new URLClassLoader(urls.toArray(new URL[0]),
                    Libraries.class.getClassLoader());
            resolver = (PomResolver) loader.loadClass(
                    "org.mariadb.psm.maven.MavenPomResolver")
                    .getDeclaredConstructor().newInstance();
            return resolver;
        } catch (IOException | URISyntaxException
                | ReflectiveOperationException | LinkageError e) {
            throw new LibraryException(NO_MAVEN + ": " + e, e);
        }
    }

    /*
      load_library(): body is the jar's full path when external, else the
      code after AS, and version that of the definition. Returns null for
      success, else the error.
    */
    public static synchronized String load(int op, String db, String name,
                                           boolean external, String body,
                                           String version) {
        notes.clear();
        try {
            if (op == DROP) {
                store.drop(db, name);
                return null;
            }
            if (op == OPTIMIZE) {
                /* What a load left behind, and what others left, may go */
                try {
                    return install(external, db, name, body, version);
                } finally {
                    store.scan();
                }
            }
            return install(external, db, name, body, version);
        } catch (LibraryException e) {
            return e.getMessage();
        } catch (RuntimeException e) {
            return UDFException.describe(e);
        }
    }

    private static String install(boolean external, String db, String name,
                                  String body, String version)
            throws LibraryException {
        if (!external) {
            List<Path> readOnly = Files.isDirectory(SYSTEM_REPOSITORY)
                    ? Collections.singletonList(SYSTEM_REPOSITORY)
                    : Collections.<Path>emptyList();
            store.install(db, name, version, resolver().resolve(body,
                    store.artifacts(), readOnly));
            return null;
        }
        store.install(db, name, version,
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

    /*
      Whether there is a copy of the library as it is now, of that version:
      else the server is asked
    */
    public static boolean has(String db, String name, String version) {
        return store.current(db, name, version) != null;
    }
}
