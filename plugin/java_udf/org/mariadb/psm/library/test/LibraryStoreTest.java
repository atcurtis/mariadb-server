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
import static org.junit.Assert.assertNotEquals;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Arrays;
import java.util.List;

import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;
import org.mariadb.psm.library.LibraryStore;

public class LibraryStoreTest {
    @Rule public TemporaryFolder tmp = new TemporaryFolder();

    Path file(String name, String text) throws Exception {
        Path p = tmp.getRoot().toPath().resolve("in").resolve(name);
        Files.createDirectories(p.getParent());
        Files.write(p, text.getBytes("UTF-8"));
        return p;
    }

    Path root() {
        return tmp.getRoot().toPath().resolve("java");
    }

    LibraryStore store() throws Exception {
        return new LibraryStore(root());
    }

    /* A copy no library names, with a lock of pid */
    Path stray(String name, long pid) throws Exception {
        Path d = root().resolve("cache")
                .resolve("test." + name + ".20000101-000000.000000000");
        Files.createDirectories(d);
        Files.createFile(d.resolve("lock." + pid));
        return d;
    }

    static long deadPid() throws Exception {
        Process p = new ProcessBuilder("true").start();
        p.waitFor();
        return p.pid();
    }

    @Test public void encodeKeepsPlainNames() {
        assertEquals("lib_1", LibraryStore.encode("lib_1"));
    }

    @Test public void encodeEscapesTheRest() {
        assertEquals("a@002eb@002f@00e9", LibraryStore.encode("a.b/\u00e9"));
    }

    @Test public void installThenJars() throws Exception {
        LibraryStore s = store();
        Path a = file("a.jar", "a"), b = file("b.jar", "b");
        String copy = s.install("test", "l", "v1", Arrays.asList(a, b));
        assertEquals(copy, s.current("test", "l", "v1"));
        assertTrue(copy.startsWith("test.l."));
        assertTrue(Files.isSymbolicLink(root().resolve("libs").resolve("test.l")));
        List<Path> jars = s.jars(copy);
        assertEquals(2, jars.size());
        assertTrue(jars.get(0).getFileName().toString().endsWith("a.jar"));
        assertTrue(jars.get(1).getFileName().toString().endsWith("b.jar"));
        assertEquals("b", new String(Files.readAllBytes(jars.get(1)), "UTF-8"));
    }

    @Test public void sameJarsKeepTheCopy() throws Exception {
        LibraryStore s = store();
        Path a = file("a.jar", "a");
        String first = s.install("test", "l", "v1", Arrays.asList(a));
        assertEquals(first, s.install("test", "l", "v1", Arrays.asList(a)));
    }

    @Test public void otherJarsReplaceTheCopy() throws Exception {
        LibraryStore s = store();
        String first = s.install("test", "l", "v1", Arrays.asList(file("a.jar", "a")));
        String second = s.install("test", "l", "v1",
                Arrays.asList(file("a.jar", "changed")));
        assertNotEquals(first, second);
        assertEquals(second, s.current("test", "l", "v1"));
        assertFalse(Files.exists(root().resolve("cache").resolve(first)));
    }

    @Test public void aHeldCopyStaysUntilReleased() throws Exception {
        LibraryStore s = store();
        String first = s.install("test", "l", "v1", Arrays.asList(file("a.jar", "a")));
        assertEquals(first, s.hold("test", "l", "v1"));
        String second = s.install("test", "l", "v1",
                Arrays.asList(file("a.jar", "changed")));
        Path old = root().resolve("cache").resolve(first);
        assertTrue(Files.exists(old));
        assertEquals(second, s.hold("test", "l", "v1"));
        s.release(first);
        assertFalse(Files.exists(old));
        s.release(second);
        assertTrue(Files.exists(root().resolve("cache").resolve(second)));
    }

    @Test public void shutdownLetsHeldCopiesGo() throws Exception {
        LibraryStore s = store();
        String first = s.install("test", "l", "v1", Arrays.asList(file("a.jar", "a")));
        s.hold("test", "l", "v1");
        s.install("test", "l", "v1", Arrays.asList(file("a.jar", "changed")));
        s.shutdown();
        assertFalse(Files.exists(root().resolve("cache").resolve(first)));
    }

    @Test public void dropRemovesLinkAndCopy() throws Exception {
        LibraryStore s = store();
        String copy = s.install("test", "l", "v1", Arrays.asList(file("a.jar", "a")));
        s.drop("test", "l");
        assertNull(s.current("test", "l", "v1"));
        assertNull(s.hold("test", "l", "v1"));
        assertFalse(Files.exists(root().resolve("cache").resolve(copy)));
    }

    @Test public void scanRemovesStraysOfProcessesGone() throws Exception {
        LibraryStore s = store();
        String copy = s.install("test", "l", "v1", Arrays.asList(file("a.jar", "a")));
        Path gone = stray("gone", deadPid()), held = stray("held", 1);
        s.scan();
        assertFalse(Files.exists(gone));
        assertTrue(Files.exists(held));
        assertTrue(Files.exists(root().resolve("cache").resolve(copy)));
    }

    @Test public void pseudoLinks() throws Exception {
        LibraryStore s = new LibraryStore(root(), true);
        String first = s.install("test", "l", "v1", Arrays.asList(file("a.jar", "a")));
        Path sym = root().resolve("libs").resolve("test.l.sym");
        assertTrue(Files.isRegularFile(sym));
        assertFalse(Files.exists(root().resolve("libs").resolve("test.l")));
        assertEquals(first, s.current("test", "l", "v1"));
        String second = s.install("test", "l", "v1",
                Arrays.asList(file("a.jar", "changed")));
        assertEquals(second, s.current("test", "l", "v1"));
        assertFalse(Files.exists(root().resolve("cache").resolve(first)));
        s.drop("test", "l");
        assertFalse(Files.exists(sym));
    }

    @Test public void aCopyIsOfOneVersion() throws Exception {
        LibraryStore s = store();
        Path a = file("a.jar", "a");
        String first = s.install("test", "l", "a", Arrays.asList(a));
        assertNull(s.current("test", "l", "b"));
        assertNull(s.hold("test", "l", "b"));
        assertEquals(first, s.current("test", "l", "a"));
        /* The same jars: only the version tells them apart */
        String second = s.install("test", "l", "b", Arrays.asList(a));
        assertNotEquals(first, second);
        assertNull(s.hold("test", "l", "a"));
        assertEquals(second, s.hold("test", "l", "b"));
        s.release(second);
        /* Nothing held the first, nor does a hold which found another */
        assertFalse(Files.exists(root().resolve("cache").resolve(first)));
        assertFalse(Files.exists(root().resolve("cache").resolve(second)
                .resolve("lock." + ProcessHandle.current().pid())));
        /* One of before copies had a version */
        Files.delete(root().resolve("cache").resolve(second).resolve("version"));
        assertNull(s.current("test", "l", "b"));
    }

    @Test public void noLibrary() throws Exception {
        LibraryStore s = store();
        assertNull(s.current("test", "never", "v1"));
        assertNull(s.hold("test", "never", "v1"));
    }
}
