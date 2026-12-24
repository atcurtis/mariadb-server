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
package org.mariadb.psm.maven;

import java.io.ByteArrayInputStream;
import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

import org.apache.maven.model.Dependency;
import org.apache.maven.model.Exclusion;
import org.apache.maven.model.Model;
import org.apache.maven.model.Repository;
import org.apache.maven.model.io.DefaultModelReader;
import org.apache.maven.model.io.ModelReader;
import org.apache.maven.repository.internal.MavenRepositorySystemUtils;
import org.eclipse.aether.DefaultRepositorySystemSession;
import org.eclipse.aether.RepositorySystem;
import org.eclipse.aether.artifact.Artifact;
import org.eclipse.aether.artifact.DefaultArtifact;
import org.eclipse.aether.collection.CollectRequest;
import org.eclipse.aether.connector.basic.BasicRepositoryConnectorFactory;
import org.eclipse.aether.impl.DefaultServiceLocator;
import org.eclipse.aether.repository.LocalRepository;
import org.eclipse.aether.repository.RemoteRepository;
import org.eclipse.aether.repository.WorkspaceReader;
import org.eclipse.aether.repository.WorkspaceRepository;
import org.eclipse.aether.resolution.ArtifactResult;
import org.eclipse.aether.resolution.DependencyRequest;
import org.eclipse.aether.resolution.DependencyResolutionException;
import org.eclipse.aether.spi.connector.RepositoryConnectorFactory;
import org.eclipse.aether.spi.connector.transport.TransporterFactory;
import org.eclipse.aether.transport.file.FileTransporterFactory;
import org.eclipse.aether.transport.wagon.WagonProvider;
import org.eclipse.aether.transport.wagon.WagonTransporterFactory;
import org.eclipse.aether.util.artifact.JavaScopes;
import org.eclipse.aether.util.filter.DependencyFilterUtils;
import org.mariadb.psm.library.LibraryException;
import org.mariadb.psm.library.PomResolver;

/*
  A pom library on the distribution's Maven Resolver: the dependencies of
  the pom, with theirs, as Maven would put them on a compile and runtime
  class path. The service locator it is built with is in all the resolver
  versions the distributions have.
*/
public class MavenPomResolver implements PomResolver {
    private final RepositorySystem system;

    public MavenPomResolver() {
        DefaultServiceLocator locator =
                MavenRepositorySystemUtils.newServiceLocator();
        locator.addService(RepositoryConnectorFactory.class,
                BasicRepositoryConnectorFactory.class);
        locator.addService(TransporterFactory.class,
                FileTransporterFactory.class);
        locator.addService(TransporterFactory.class,
                WagonTransporterFactory.class);
        locator.setService(WagonProvider.class, HttpWagonProvider.class);
        system = locator.getService(RepositorySystem.class);
    }

    @Override public List<Path> resolve(String pom, Path localRepository,
                                        List<Path> readOnlyRepositories)
            throws LibraryException {
        Model model = read(pom);
        DefaultRepositorySystemSession session =
                MavenRepositorySystemUtils.newSession();
        session.setLocalRepositoryManager(system.newLocalRepositoryManager(
                session, new LocalRepository(localRepository.toFile())));
        session.setWorkspaceReader(new ReadOnly(readOnlyRepositories));
        /* Only the pom says where to look: not the poms it leads to */
        session.setIgnoreArtifactDescriptorRepositories(true);

        List<RemoteRepository> remotes = new ArrayList<>();
        for (Repository r : model.getRepositories())
            remotes.add(new RemoteRepository.Builder(r.getId(),
                    r.getLayout() == null ? "default" : r.getLayout(),
                    r.getUrl()).build());
        CollectRequest collect = new CollectRequest();
        collect.setRepositories(remotes);
        for (Dependency d : model.getDependencies()) {
            List<org.eclipse.aether.graph.Exclusion> exclusions =
                    new ArrayList<>();
            for (Exclusion e : d.getExclusions())
                exclusions.add(new org.eclipse.aether.graph.Exclusion(
                        e.getGroupId(), e.getArtifactId(), "*", "*"));
            collect.addDependency(new org.eclipse.aether.graph.Dependency(
                    new DefaultArtifact(d.getGroupId(), d.getArtifactId(),
                            d.getClassifier(), d.getType() == null ? "jar"
                                    : d.getType(), d.getVersion()),
                    d.getScope() == null ? JavaScopes.COMPILE : d.getScope(),
                    d.isOptional(), exclusions));
        }
        DependencyRequest request = new DependencyRequest(collect,
                DependencyFilterUtils.classpathFilter(JavaScopes.COMPILE,
                        JavaScopes.RUNTIME));
        List<Path> jars = new ArrayList<>();
        try {
            for (ArtifactResult result : system.resolveDependencies(session,
                    request).getArtifactResults()) {
                File file = result.getArtifact().getFile();
                if (file != null)
                    jars.add(file.toPath());
            }
        } catch (DependencyResolutionException e) {
            throw new LibraryException(message(e), e);
        }
        return jars;
    }

    private static Model read(String pom) throws LibraryException {
        ModelReader reader = new DefaultModelReader();
        try {
            return reader.read(new ByteArrayInputStream(
                    pom.getBytes(StandardCharsets.UTF_8)),
                    Collections.singletonMap(ModelReader.IS_STRICT, true));
        } catch (IOException e) {
            throw new LibraryException("the pom can not be read: "
                    + e.getMessage(), e);
        }
    }

    /* The innermost cause names the artifact which was not found */
    private static String message(Throwable e) {
        String text = e.getMessage();
        for (Throwable t = e.getCause(); t != null; t = t.getCause())
            if (t.getMessage() != null)
                text = t.getMessage();
        return text;
    }

    /*
      Directories in the Maven layout which are read and never written, as
      the distribution's /usr/share/maven-repo
    */
    private static final class ReadOnly implements WorkspaceReader {
        private final List<Path> dirs;
        private final WorkspaceRepository repository =
                new WorkspaceRepository("psm-read-only");

        ReadOnly(List<Path> dirs) {
            this.dirs = dirs;
        }

        @Override public WorkspaceRepository getRepository() {
            return repository;
        }

        private static Path versionDir(Path dir, Artifact a) {
            return dir.resolve(a.getGroupId().replace('.', '/'))
                    .resolve(a.getArtifactId()).resolve(a.getBaseVersion());
        }

        @Override public File findArtifact(Artifact a) {
            String name = a.getArtifactId() + "-" + a.getBaseVersion()
                    + (a.getClassifier().isEmpty() ? ""
                            : "-" + a.getClassifier())
                    + "." + a.getExtension();
            for (Path dir : dirs) {
                Path file = versionDir(dir, a).resolve(name);
                if (Files.isRegularFile(file))
                    return file.toFile();
            }
            return null;
        }

        @Override public List<String> findVersions(Artifact a) {
            List<String> versions = new ArrayList<>();
            for (Path dir : dirs) {
                File[] found = versionDir(dir, a).getParent().toFile()
                        .listFiles(File::isDirectory);
                if (found != null)
                    for (File f : found)
                        versions.add(f.getName());
            }
            return versions;
        }
    }
}
