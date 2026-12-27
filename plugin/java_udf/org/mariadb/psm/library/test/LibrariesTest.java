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
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

import java.io.OutputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.jar.Attributes;
import java.util.jar.JarOutputStream;
import java.util.jar.Manifest;

import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;
import org.mariadb.psm.library.Libraries;

public class LibrariesTest {
    @Rule public TemporaryFolder tmp = new TemporaryFolder();

    /* psm_library_dir may be made after the virtual machine starts */
    @Test public void libraryDirMadeLater() throws Exception {
        Path root = tmp.getRoot().toPath();
        Path dir = root.resolve("later");
        Libraries.init(root.resolve("cache").toString(), dir.toString(), "", false);
        Files.createDirectories(dir);
        Manifest m = new Manifest();
        m.getMainAttributes().put(Attributes.Name.MANIFEST_VERSION, "1.0");
        m.getMainAttributes().put(Attributes.Name.CLASS_PATH, "b.jar");
        try (OutputStream out = Files.newOutputStream(dir.resolve("a.jar"))) {
            new JarOutputStream(out, m).close();
        }
        try (OutputStream out = Files.newOutputStream(dir.resolve("b.jar"))) {
            new JarOutputStream(out).close();
        }
        assertNull(Libraries.load(0, "test", "l", true,
                dir.resolve("a.jar").toString(), "a"));
        assertTrue(Libraries.has("test", "l", "a"));
        assertFalse(Libraries.has("test", "l", "b"));
        assertEquals(0, Libraries.notes().length);
    }
}
