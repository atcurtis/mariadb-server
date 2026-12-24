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
import java.net.URI;
import java.net.URISyntaxException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Set;
import java.util.jar.Attributes;
import java.util.jar.JarFile;
import java.util.jar.Manifest;

/*
  A library which is a jar: the jar, and the jars its manifest's Class-Path
  names, and theirs in turn.

  An entry of a Class-Path names one jar, relative to the jar which names it
  or by its path (file: or an absolute path): the directories are never
  searched for a name. Where symbolic links lead, it must be in one of the
  permitted directories, psm_library_dir and those of java_class_path_dirs,
  as the server keeps the library's own file to psm_library_dir.
*/
public final class JarLibrary {
    private JarLibrary() {}

    /*
      The jars, depth first and each once, the given one first. permitted
      are directories as Path.toRealPath() gives them.
    */
    public static List<Path> closure(Path jar, List<Path> permitted)
            throws LibraryException {
        Set<Path> seen = new LinkedHashSet<>();
        add(jar.toAbsolutePath(), permitted, seen);
        return new ArrayList<>(seen);
    }

    private static void add(Path jar, List<Path> permitted, Set<Path> seen)
            throws LibraryException {
        Path real;
        try {
            real = jar.toRealPath();
        } catch (IOException e) {
            throw new LibraryException("can not read the jar " + jar + ": " + e);
        }
        if (!seen.add(real))
            return;
        for (String entry : classPath(real)) {
            Path next = entryPath(real, entry);
            if (!Files.exists(next))
                throw new LibraryException("jar " + next + " named by " + real
                        + "'s Class-Path is missing");
            Path nextReal;
            try {
                nextReal = next.toRealPath();
            } catch (IOException e) {
                throw new LibraryException("can not read the jar " + next
                        + " named by " + real + "'s Class-Path: " + e);
            }
            if (!inside(nextReal, permitted))
                throw new LibraryException(entry + " in " + real
                        + "'s Class-Path is outside psm_library_dir and "
                        + "java_class_path_dirs");
            add(nextReal, permitted, seen);
        }
    }

    /* The entries of the jar's Class-Path, none if it has no manifest */
    private static List<String> classPath(Path jar) throws LibraryException {
        List<String> entries = new ArrayList<>();
        try (JarFile file = new JarFile(jar.toFile())) {
            Manifest manifest = file.getManifest();
            String value = manifest == null ? null
                    : manifest.getMainAttributes().getValue(
                            Attributes.Name.CLASS_PATH);
            if (value != null)
                for (String entry : value.trim().split("\\s+"))
                    if (!entry.isEmpty())
                        entries.add(entry);
        } catch (IOException e) {
            throw new LibraryException("can not read the jar " + jar + ": " + e);
        }
        return entries;
    }

    /* A Class-Path entry is a URL, relative to the jar which has it */
    private static Path entryPath(Path jar, String entry)
            throws LibraryException {
        URI uri;
        try {
            uri = jar.toUri().resolve(new URI(entry));
        } catch (URISyntaxException e) {
            throw new LibraryException(entry + " in " + jar
                    + "'s Class-Path is not a file: " + e.getMessage());
        }
        if (!"file".equals(uri.getScheme()))
            throw new LibraryException(entry + " in " + jar
                    + "'s Class-Path is not a file");
        return Paths.get(uri);
    }

    private static boolean inside(Path real, List<Path> permitted) {
        for (Path dir : permitted)
            if (real.startsWith(dir) && !real.equals(dir))
                return true;
        return false;
    }
}
