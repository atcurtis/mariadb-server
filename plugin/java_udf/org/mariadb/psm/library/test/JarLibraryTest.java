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
package org.mariadb.psm.library.test;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

import java.io.OutputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.jar.Attributes;
import java.util.jar.JarOutputStream;
import java.util.jar.Manifest;

import org.junit.Before;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;
import org.mariadb.psm.library.JarLibrary;
import org.mariadb.psm.library.LibraryException;

public class JarLibraryTest {
    @Rule public TemporaryFolder tmp = new TemporaryFolder();

    Path dir, outside;
    List<Path> permitted;

    @Before public void dirs() throws Exception {
        dir = tmp.newFolder("lib").toPath().toRealPath();
        outside = tmp.newFolder("outside").toPath().toRealPath();
        permitted = Collections.singletonList(dir);
    }

    /* A jar with a manifest whose Class-Path is classPath, or none if null */
    static Path jar(Path where, String name, String classPath)
            throws Exception {
        Path p = where.resolve(name);
        Files.createDirectories(p.getParent());
        try (OutputStream out = Files.newOutputStream(p)) {
            if (classPath == null) {
                new JarOutputStream(out).close();
            } else {
                Manifest m = new Manifest();
                m.getMainAttributes().put(Attributes.Name.MANIFEST_VERSION, "1.0");
                m.getMainAttributes().put(Attributes.Name.CLASS_PATH, classPath);
                new JarOutputStream(out, m).close();
            }
        }
        return p;
    }

    static List<String> names(List<Path> jars) {
        String[] n = new String[jars.size()];
        for (int i = 0; i < n.length; i++)
            n[i] = jars.get(i).getFileName().toString();
        return Arrays.asList(n);
    }

    String refused(Path start, List<Path> allowed) {
        try {
            JarLibrary.closure(start, allowed);
            fail("loaded");
        } catch (LibraryException e) {
            return e.getMessage();
        }
        return null;
    }

    @Test public void closureFollowsClassPath() throws Exception {
        Path a = jar(dir, "a.jar", "b.jar");
        jar(dir, "b.jar", "sub/c.jar");
        jar(dir, "sub/c.jar", null);
        assertEquals(Arrays.asList("a.jar", "b.jar", "c.jar"),
                names(JarLibrary.closure(a, permitted)));
    }

    @Test public void closureStopsAtLoops() throws Exception {
        Path a = jar(dir, "a.jar", "b.jar b.jar");
        jar(dir, "b.jar", "a.jar");
        assertEquals(Arrays.asList("a.jar", "b.jar"),
                names(JarLibrary.closure(a, permitted)));
    }

    @Test public void closureMissingJar() throws Exception {
        Path a = jar(dir, "a.jar", "x.jar");
        String message = refused(a, permitted);
        assertTrue(message, message.contains("x.jar"));
        assertTrue(message, message.contains("a.jar"));
        assertTrue(message, message.contains("missing"));
    }

    @Test public void closureNoManifest() throws Exception {
        Path a = jar(dir, "a.jar", null);
        assertEquals(Arrays.asList("a.jar"),
                names(JarLibrary.closure(a, permitted)));
    }

    @Test public void closureRefusesEscape() throws Exception {
        jar(outside, "x.jar", null);
        Path up = jar(dir, "up.jar", "../outside/x.jar");
        Path absolute = jar(dir, "abs.jar", outside.resolve("x.jar").toString());
        Files.createSymbolicLink(dir.resolve("link.jar"), outside.resolve("x.jar"));
        Path link = jar(dir, "viaLink.jar", "link.jar");
        for (Path start : Arrays.asList(up, absolute, link)) {
            String message = refused(start, permitted);
            assertTrue(message, message.contains("outside psm_library_dir"));
            assertTrue(message, message.contains(start.getFileName().toString()));
        }
    }

    @Test public void closurePermittedDir() throws Exception {
        jar(outside, "x.jar", null);
        Path a = jar(dir, "a.jar", outside.resolve("x.jar").toUri().toString());
        assertEquals(Arrays.asList("a.jar", "x.jar"),
                names(JarLibrary.closure(a, Arrays.asList(dir, outside))));
    }

    @Test public void closureNoSearch() throws Exception {
        jar(outside, "x.jar", null);
        Path a = jar(dir, "a.jar", "x.jar");
        String message = refused(a, Arrays.asList(dir, outside));
        assertTrue(message, message.contains("missing"));
    }

    @Test public void closureRefusesOtherSchemes() throws Exception {
        Path a = jar(dir, "a.jar", "http://example.com/x.jar");
        String message = refused(a, permitted);
        assertTrue(message, message.contains("http://example.com/x.jar"));
    }
}
