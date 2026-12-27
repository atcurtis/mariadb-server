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
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.assertNotSame;
import static org.junit.Assert.assertSame;
import static org.junit.Assert.fail;

import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Collections;
import java.util.jar.JarEntry;
import java.util.jar.JarOutputStream;

import org.junit.Before;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;
import org.mariadb.psm.library.Libraries;
import org.mariadb.psm.library.LibraryException;
import org.mariadb.psm.library.LibraryLoaders;
import org.mariadb.psm.library.LibraryStore;

/* A resource, which a loader finds as it finds a class, stands for a class */
public class LibraryLoadersTest {
    @Rule public TemporaryFolder tmp = new TemporaryFolder();

    LibraryStore store;

    @Before public void init() throws Exception {
        Path root = tmp.getRoot().toPath();
        Libraries.init(root.toString(), root.toString(), "", false);
        store = new LibraryStore(root.resolve("java"));
    }

    /* Library test.<name>: a jar whose which.txt says text */
    void library(String name, String text) throws Exception {
        Path jar = tmp.getRoot().toPath().resolve(name + "-" + text + ".jar");
        try (OutputStream out = Files.newOutputStream(jar);
             JarOutputStream j = new JarOutputStream(out)) {
            j.putNextEntry(new JarEntry("which.txt"));
            j.write(text.getBytes(StandardCharsets.UTF_8));
        }
        store.install("test", name, "v1", Collections.singletonList(jar));
    }

    static String key(String name) {
        return "test\0" + name + "\0v1";
    }

    static String which(ClassLoader loader) throws Exception {
        try (InputStream in = loader.getResourceAsStream("which.txt")) {
            byte[] b = new byte[64];
            int n = in.read(b);
            return new String(b, 0, n, StandardCharsets.UTF_8);
        }
    }

    @Test public void sameListShares() throws Exception {
        library("x", "x");
        ClassLoader one = LibraryLoaders.acquire(new String[] { key("x") });
        ClassLoader two = LibraryLoaders.acquire(new String[] { key("x") });
        assertSame(one, two);
        LibraryLoaders.release(one);
        LibraryLoaders.release(two);
    }

    @Test public void orderMatters() throws Exception {
        library("x", "x");
        library("y", "y");
        ClassLoader xy = LibraryLoaders.acquire(new String[] { key("x"), key("y") });
        ClassLoader yx = LibraryLoaders.acquire(new String[] { key("y"), key("x") });
        assertNotSame(xy, yx);
        assertEquals("x", which(xy));
        assertEquals("y", which(yx));
        LibraryLoaders.release(xy);
        LibraryLoaders.release(yx);
    }

    @Test public void staleReplaced() throws Exception {
        library("x", "x");
        ClassLoader old = LibraryLoaders.acquire(new String[] { key("x") });
        assertEquals("x", which(old));
        library("x", "x2");
        ClassLoader fresh = LibraryLoaders.acquire(new String[] { key("x") });
        assertNotSame(old, fresh);
        assertEquals("x2", which(fresh));
        LibraryLoaders.release(old);
        LibraryLoaders.release(fresh);
    }

    @Test public void aLoaderHoldsItsCopy() throws Exception {
        library("x", "x");
        Path copy = tmp.getRoot().toPath().resolve("java").resolve("cache")
                .resolve(store.current("test", "x", "v1"));
        ClassLoader old = LibraryLoaders.acquire(new String[] { key("x") });
        library("x", "x2");
        ClassLoader fresh = LibraryLoaders.acquire(new String[] { key("x") });
        assertTrue(Files.exists(copy));
        assertEquals("x", which(old));
        LibraryLoaders.release(old);
        assertFalse(Files.exists(copy));
        LibraryLoaders.release(fresh);
    }

    @Test public void missingLibrary() throws Exception {
        try {
            LibraryLoaders.acquire(new String[] { key("never") });
            fail("acquired");
        } catch (LibraryException e) {
            assertEquals("LIBRARY test.never is not loaded", e.getMessage());
        }
    }

    @Test public void jarOnceInList() throws Exception {
        Path b = tmp.getRoot().toPath().resolve("b.jar");
        try (OutputStream out = Files.newOutputStream(b);
             JarOutputStream j = new JarOutputStream(out)) {
            j.putNextEntry(new JarEntry("which.txt"));
            j.write("b".getBytes(StandardCharsets.UTF_8));
        }
        store.install("test", "p", "v1", Collections.singletonList(b));
        store.install("test", "q", "v1", Collections.singletonList(b));
        ClassLoader pq = LibraryLoaders.acquire(new String[] { key("p"), key("q") });
        assertEquals(1, ((java.net.URLClassLoader) pq).getURLs().length);
        LibraryLoaders.release(pq);
    }
}
