package io.github.p5rrecomp;

import java.io.*;
import java.nio.file.*;
import java.util.*;

public class PatchModsTest {
    public static void main(String[] args) throws Exception {
        File root = Files.createTempDirectory("patchmods").toFile();
        PatchMods mods = new PatchMods(root);
        for (int i = 0; i < 2; i++) {
            try (InputStream in = Files.newInputStream(Paths.get(args[i]))) {
                mods.add("PATCH1.CPK", in);
            }
        }
        mods.save();
        mods = new PatchMods(root);
        if (mods.list.size()!=2 || mods.list.get(1).lost!=1 || mods.list.get(0).wins!=1)
            throw new AssertionError("same name or collision");
        Files.copy(mods.index.toPath(), Paths.get(args[2],"two.idx"), StandardCopyOption.REPLACE_EXISTING);
        Collections.swap(mods.list,0,1);
        mods.save();
        Files.copy(mods.index.toPath(), Paths.get(args[2],"swap.idx"), StandardCopyOption.REPLACE_EXISTING);
        mods.list.get(0).on=false;
        mods.save();
        Files.copy(mods.index.toPath(), Paths.get(args[2],"one.idx"), StandardCopyOption.REPLACE_EXISTING);
        byte[] before=Files.readAllBytes(mods.index.toPath());
        try {
            mods.add("bad.cpk", new ByteArrayInputStream(new byte[12]));
            throw new AssertionError("invalid CPK");
        } catch (IOException expected) {}
        if(!Arrays.equals(before,Files.readAllBytes(mods.index.toPath()))) throw new AssertionError("rollback");
        PatchMods legacy = new PatchMods(Files.createTempDirectory("legacy").toFile());
        Files.createDirectories(legacy.legacy.getParentFile().toPath());
        Files.copy(Paths.get(args[0]), legacy.legacy.toPath());
        legacy = new PatchMods(legacy.dir.getParentFile().getParentFile());
        if (legacy.list.size()!=1 || legacy.list.get(0).id!=0) throw new AssertionError("legacy discovery");
        legacy.list.get(0).on=false;
        legacy.save();
        if (new PatchMods(legacy.dir.getParentFile().getParentFile()).list.get(0).on ||
                !Arrays.equals(Files.readAllBytes(legacy.legacy.toPath()), Files.readAllBytes(Paths.get(args[0]))))
            throw new AssertionError("legacy disable changed original");
        System.out.println(root);
    }
}
