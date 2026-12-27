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
import java.nio.charset.StandardCharsets;
import java.nio.file.DirectoryNotEmptyException;
import java.nio.file.DirectoryStream;
import java.nio.file.FileAlreadyExistsException;
import java.nio.file.Files;
import java.nio.file.NoSuchFileException;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.nio.file.StandardCopyOption;
import java.time.Instant;
import java.time.ZoneOffset;
import java.time.format.DateTimeFormatter;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Comparator;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.stream.Stream;

/*
  The libraries the plugin has loaded, on disk under <psm_cache_dir>/java:

    libs/<db>.<name>      a symbolic link to ../cache/<copy>, or where those
                          need a privilege (Windows) <db>.<name>.sym, a file
                          holding cache/<copy>
    cache/<copy>/         <db>.<name>.<YYYYMMDD-HHMMSS>.<nanoseconds>
      lib/NNN-<jar>       its jars, in class path order
      version             the version of the definition it is of
      lock.<pid>          a process which uses the copy
      zombie.<pid>        the copy is to go, once it has no locks

  The names are encoded, so that neither has a '.' or a '/'. A load writes
  a new copy and replaces the link by a rename, so that a reader, in this
  process or another, has the old copy or the new one; a failed load
  leaves the old one, and one of the same version which finds the same jars
  keeps it. Another cache directory can have a copy which a load here didn't
  reach: its version tells that it is of an older definition. The copy
  the link left becomes a zombie, and goes when no process holds a lock on
  it; a lock of a process which is gone does not count. A reader takes its
  lock before it looks for a zombie, and the one making a zombie writes it
  before it looks for locks, so that one of them sees the other.
*/
public final class LibraryStore {
    static final String LIBS = "libs", CACHE = "cache", LIB = "lib",
                        VERSION = "version";

    private static final DateTimeFormatter TIME =
            DateTimeFormatter.ofPattern("yyyyMMdd-HHmmss").withZone(ZoneOffset.UTC);

    private final Path root;
    private final boolean pseudoLinks;
    private static final long pid = ProcessHandle.current().pid();
    /*
      The copies this process uses, by their directories, and how many
      times: it has a lock on each, whichever store holds it
    */
    private static final Map<Path, Integer> uses = new HashMap<>();

    public LibraryStore(Path root) {
        this(root, System.getProperty("os.name", "").startsWith("Windows"));
    }

    /* pseudoLinks: .sym files in place of symbolic links */
    public LibraryStore(Path root, boolean pseudoLinks) {
        this.root = root;
        this.pseudoLinks = pseudoLinks;
    }

    /*
      A database or library name as one path segment: letters, digits and _
      as they are, any other UTF-16 unit as @ and four hex digits
    */
    public static String encode(String name) {
        StringBuilder b = new StringBuilder();
        for (int i = 0; i < name.length(); i++) {
            char c = name.charAt(i);
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
                    || (c >= '0' && c <= '9') || c == '_')
                b.append(c);
            else
                b.append(String.format("@%04x", (int) c));
        }
        return b.toString();
    }

    /*
      Where a pom library's artifacts are kept, as Maven's local repository:
      a name with a '.' first is neither libs nor cache
    */
    public Path artifacts() {
        return root.resolve(".m2");
    }

    static String key(String db, String name) {
        return encode(db) + "." + encode(name);
    }

    private Path copyDir(String copy) {
        return root.resolve(CACHE).resolve(copy);
    }

    /* The copy the library's link names, null when there is none */
    private String resolve(String key) {
        try {
            Path libs = root.resolve(LIBS);
            String target = pseudoLinks
                    ? new String(Files.readAllBytes(libs.resolve(key + ".sym")),
                                 StandardCharsets.UTF_8).trim()
                    : Files.readSymbolicLink(libs.resolve(key)).toString();
            return Paths.get(target).getFileName().toString();
        } catch (IOException | UnsupportedOperationException e) {
            return null;
        }
    }

    /* The copy in use, null when there is none of that version */
    public String current(String db, String name, String version) {
        String copy = resolve(key(db, name));
        return copy != null && hasVersion(copy, version) ? copy : null;
    }

    /* Whether a copy is of that version; one made before versions has none */
    private boolean hasVersion(String copy, String version) {
        try {
            return version.equals(new String(
                    Files.readAllBytes(copyDir(copy).resolve(VERSION)),
                    StandardCharsets.UTF_8));
        } catch (IOException e) {
            return false;
        }
    }

    /* The jars of a copy, in class path order */
    public List<Path> jars(String copy) {
        List<Path> jars = new ArrayList<>();
        try (DirectoryStream<Path> d =
                 Files.newDirectoryStream(copyDir(copy).resolve(LIB))) {
            for (Path p : d)
                jars.add(p);
        } catch (IOException e) {
            return Collections.emptyList();
        }
        jars.sort(Comparator.comparing(p -> p.getFileName().toString()));
        return jars;
    }

    /*
      The copy in use, which this process holds until release(): null when
      the library has none of that version. One which became a zombie meanwhile is let go,
      as the link names a newer one.
    */
    public String hold(String db, String name, String version)
            throws LibraryException {
        String key = key(db, name);
        for (int tries = 0; tries < 8; tries++) {
            String copy = resolve(key);
            if (copy == null)
                return null;
            try {
                use(copy);
            } catch (NoSuchFileException e) {
                continue;
            } catch (IOException e) {
                throw new LibraryException("can not use the copy " + copy
                        + " of the library: " + e, e);
            }
            boolean zombie = hasZombie(copy);
            if (!zombie && hasVersion(copy, version))
                return copy;
            release(copy);
            if (!zombie)
                return null;
        }
        throw new LibraryException("the library " + db + "." + name
                + " is loaded again and again meanwhile");
    }

    /* The end of a use; the last removes the lock, and a zombie may go then */
    public void release(String copy) {
        synchronized (uses) {
            Integer count = uses.get(copyDir(copy));
            if (count == null)
                return;
            if (count > 1) {
                uses.put(copyDir(copy), count - 1);
                return;
            }
            uses.remove(copyDir(copy));
            try {
                Files.deleteIfExists(copyDir(copy).resolve("lock." + pid));
            } catch (IOException e) {
                /* Cleared as a stale lock of this process */
            }
        }
        if (hasZombie(copy))
            tryDelete(copy);
    }

    /* Every copy of this store this process holds is let go: the plugin stops */
    public void shutdown() {
        List<String> held = new ArrayList<>();
        Path cache = root.resolve(CACHE);
        synchronized (uses) {
            for (Path dir : uses.keySet())
                if (cache.equals(dir.getParent())) {
                    held.add(dir.getFileName().toString());
                    uses.put(dir, 1);
                }
        }
        for (String copy : held)
            release(copy);
    }

    private void use(String copy) throws IOException {
        synchronized (uses) {
            Integer count = uses.get(copyDir(copy));
            if (count == null) {
                try {
                    Files.createFile(copyDir(copy).resolve("lock." + pid));
                } catch (FileAlreadyExistsException e) {
                    /* A stale one of this process: it is used again */
                }
            }
            uses.put(copyDir(copy), count == null ? 1 : count + 1);
        }
    }

    private boolean isAlive(long other) {
        return ProcessHandle.of(other).map(ProcessHandle::isAlive).orElse(false);
    }

    /*
      The locks on a copy of processes which are alive; those of processes
      which are gone are removed, and so is one of this process which no
      longer uses it
    */
    private int liveLocks(String copy) {
        int live = 0;
        try (DirectoryStream<Path> d =
                 Files.newDirectoryStream(copyDir(copy), "lock.*")) {
            for (Path p : d) {
                long other;
                try {
                    other = Long.parseLong(p.getFileName().toString()
                                           .substring(5));
                } catch (NumberFormatException e) {
                    continue;
                }
                boolean alive;
                if (other == pid) {
                    synchronized (uses) {
                        alive = uses.containsKey(copyDir(copy));
                    }
                } else
                    alive = isAlive(other);
                if (alive)
                    live++;
                else
                    Files.deleteIfExists(p);
            }
        } catch (IOException e) {
            /* Gone, or not to be read: nothing to count */
        }
        return live;
    }

    private boolean hasZombie(String copy) {
        try (DirectoryStream<Path> d =
                 Files.newDirectoryStream(copyDir(copy), "zombie.*")) {
            return d.iterator().hasNext();
        } catch (IOException e) {
            return false;
        }
    }

    /*
      Removes a zombie copy without live locks: renamed first, so that no
      reader finds it half removed
    */
    private void tryDelete(String copy) {
        if (liveLocks(copy) > 0)
            return;
        Path dead = root.resolve(CACHE).resolve(".dead-" + copy + "-" + pid);
        try {
            Files.move(copyDir(copy), dead, StandardCopyOption.ATOMIC_MOVE);
        } catch (IOException e) {
            /* Gone already, or held open (Windows): for a later look */
            return;
        }
        delete(dead);
    }

    private void makeZombie(String copy) {
        try {
            Files.createFile(copyDir(copy).resolve("zombie." + pid));
        } catch (FileAlreadyExistsException e) {
            /* This process made it before */
        } catch (IOException e) {
            return;
        }
        tryDelete(copy);
    }

    /* Whether a copy has just these jars, so that a load changes nothing */
    private boolean sameJars(String copy, List<Path> jars) {
        List<Path> have = jars(copy);
        if (have.size() != jars.size())
            return false;
        try {
            for (int i = 0; i < jars.size(); i++)
                if (!have.get(i).getFileName().toString().equals(String.format(
                        "%03d-%s", i, jars.get(i).getFileName().toString()))
                        || !Arrays.equals(Files.readAllBytes(have.get(i)),
                                          Files.readAllBytes(jars.get(i))))
                    return false;
        } catch (IOException e) {
            return false;
        }
        return true;
    }

    /*
      Copies the jars, in order, into a new copy and makes it the one in use,
      unless the copy in use has that version and the same jars. The one it had goes when
      nothing uses it. Returns the copy.
    */
    public String install(String db, String name, String version,
                          List<Path> jars) throws LibraryException {
        String key = key(db, name);
        String current = resolve(key);
        if (current != null && hasVersion(current, version)
                && sameJars(current, jars))
            return current;

        Instant now = Instant.now();
        long nanos = now.getNano();
        String copy = key + "." + TIME.format(now) + "." + String.format("%09d", nanos);
        Path cache = root.resolve(CACHE);
        Path tmp = cache.resolve(".tmp-" + copy + "-" + pid);
        try {
            /* The new copy, with this process's lock, under a name of its own */
            Path lib = Files.createDirectories(tmp.resolve(LIB));
            for (int i = 0; i < jars.size(); i++) {
                Path jar = jars.get(i);
                Files.copy(jar, lib.resolve(String.format("%03d-%s", i,
                        jar.getFileName().toString())));
            }
            Files.write(tmp.resolve(VERSION),
                        version.getBytes(StandardCharsets.UTF_8));
            Files.createFile(tmp.resolve("lock." + pid));
            for (;;) {
                try {
                    Files.move(tmp, cache.resolve(copy),
                               StandardCopyOption.ATOMIC_MOVE);
                    break;
                } catch (FileAlreadyExistsException
                         | DirectoryNotEmptyException e) {
                    /* Another load had the same nanosecond */
                    nanos++;
                    copy = key + "." + TIME.format(now) + "."
                            + String.format("%09d", nanos);
                }
            }
        } catch (IOException e) {
            delete(tmp);
            throw new LibraryException("can not write the library's files in "
                    + cache + ": " + e, e);
        }
        synchronized (uses) {
            uses.put(copyDir(copy), 1);
        }
        try {
            link(key, copy);
        } catch (IOException e) {
            makeZombie(copy);
            release(copy);
            throw new LibraryException("can not link the library's files in "
                    + root.resolve(LIBS) + ": " + e, e);
        }
        if (current != null && !current.equals(copy))
            makeZombie(current);
        release(copy);
        return copy;
    }

    /* The link, made under a name of this process's and renamed over */
    private void link(String key, String copy) throws IOException {
        Path libs = Files.createDirectories(root.resolve(LIBS));
        Path tmp = libs.resolve(".tmp-" + key + "-" + pid);
        Files.deleteIfExists(tmp);
        if (pseudoLinks) {
            Files.write(tmp, (CACHE + "/" + copy).getBytes(StandardCharsets.UTF_8));
            Files.move(tmp, libs.resolve(key + ".sym"),
                       StandardCopyOption.ATOMIC_MOVE,
                       StandardCopyOption.REPLACE_EXISTING);
        } else {
            Files.createSymbolicLink(tmp, Paths.get("..", CACHE, copy));
            Files.move(tmp, libs.resolve(key), StandardCopyOption.ATOMIC_MOVE);
        }
    }

    /* The library is dropped: its link goes, and its copy once unused */
    public void drop(String db, String name) {
        String key = key(db, name);
        String copy = resolve(key);
        if (copy == null)
            return;
        try {
            Files.deleteIfExists(root.resolve(LIBS)
                    .resolve(pseudoLinks ? key + ".sym" : key));
        } catch (IOException e) {
            return;
        }
        makeZombie(copy);
    }

    /*
      Every copy which its library's link does not name, and which no live
      process holds, becomes a zombie and goes; so do the remains of loads
      and removals that a process which is gone left. The link is read after
      the locks are looked at: a load holds its lock on its copy until its
      link names it.
    */
    public void scan() {
        try (DirectoryStream<Path> d =
                 Files.newDirectoryStream(root.resolve(CACHE))) {
            for (Path p : d) {
                String name = p.getFileName().toString();
                if (name.startsWith(".")) {
                    int dash = name.lastIndexOf('-');
                    try {
                        if ((name.startsWith(".dead-") || name.startsWith(".tmp-"))
                                && !isAlive(Long.parseLong(name.substring(dash + 1))))
                            delete(p);
                    } catch (NumberFormatException | IndexOutOfBoundsException e) {
                        /* Not one of these */
                    }
                    continue;
                }
                String[] parts = name.split("\\.");
                if (parts.length != 4 || liveLocks(name) > 0)
                    continue;
                if (name.equals(resolve(parts[0] + "." + parts[1])))
                    continue;
                makeZombie(name);
            }
        } catch (IOException e) {
            /* No copies yet */
        }
    }

    static void delete(Path path) {
        try (Stream<Path> s = Files.walk(path)) {
            s.sorted(Comparator.reverseOrder()).forEach(p -> {
                try {
                    Files.delete(p);
                } catch (IOException e) {
                    /* What is left is ignored: no link names it */
                }
            });
        } catch (NoSuchFileException e) {
            /* Nothing to delete */
        } catch (IOException e) {
            /* As above */
        }
    }
}
