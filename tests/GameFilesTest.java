package io.github.p5rrecomp;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Arrays;

public class GameFilesTest {
    public static void main(String[] args) throws Exception {
        Path root = Files.createTempDirectory("p5r-game-files");
        Path downloads = Files.createDirectories(root.resolve("Downloads/网盘/游戏"));
        Path copy = Files.createFile(downloads.resolve("随便改名.NSP"));
        Path other = Files.createFile(root.resolve("other.xci"));
        Path keys = Files.write(downloads.resolve("prod.keys"),
                Arrays.asList("master_key_00 = 00000000000000000000000000000000"));
        Path deeper = Files.createDirectories(downloads.resolve("deeper"));
        Files.createFile(deeper.resolve("excluded.nsp"));
        Files.createFile(downloads.resolve("partial.nsp.tmp"));
        GameFiles found = new GameFiles();
        found.scan(downloads.toFile(), 0, 1);
        found.scan(root.toFile(), 3, 1200);
        if (!Arrays.asList(copy.toFile(), other.toFile()).equals(new java.util.ArrayList<>(found.games))
                || !keys.toFile().equals(found.findKeys()[0])) throw new AssertionError("folder priority or depth");

        Files.write(keys, Arrays.asList("unrelated file"));
        Path renamed = Files.write(downloads.resolve("自定义 title (1).KEYS"),
                Arrays.asList("# example", "master_key_00 = 00000000000000000000000000000000"));
        Path title = Files.write(downloads.resolve("另一个文件.keys"),
                Arrays.asList("00000000000000000000000000000000 = 00000000000000000000000000000000"));
        GameFiles renamedFiles = new GameFiles();
        renamedFiles.scan(root.toFile(), 3, 1200);
        java.io.File[] detected = renamedFiles.findKeys();
        if (!renamed.toFile().equals(detected[0]) || !title.toFile().equals(detected[1]))
            throw new AssertionError("renamed keys or invalid standard name");

        Files.write(keys, Arrays.asList("master_key_00 = 00000000000000000000000000000000"));
        if (!keys.toFile().equals(renamedFiles.findKeys()[0])) throw new AssertionError("prefer standard name");
        Path invalid = Files.createDirectory(root.resolve("invalid"));
        Files.write(invalid.resolve("prod.keys"), Arrays.asList("header_key = broken"));
        Files.write(invalid.resolve("title.keys"), new byte[]{0, 1, 2});
        Files.write(invalid.resolve("pipelines_13b5_d8300010_v2.keys"), Files.readAllBytes(keys));
        Files.write(invalid.resolve("prod.keys.txt"), Files.readAllBytes(keys));
        GameFiles unrelated = new GameFiles();
        unrelated.scan(invalid.toFile(), 0, 1);
        for (java.io.File f : unrelated.findKeys()) if (f != null) throw new AssertionError("unrelated file");

        Path cache = Files.createDirectory(root.resolve("spirv"));
        Path marker = cache.resolve("import.txt");
        String id = "708BCACA873EA32B";
        Files.write(marker, Arrays.asList("old name.nsp", id, "29589 shaders"));
        if (GameFiles.cachedBuild(root.toFile()) != null) throw new AssertionError("empty cache");
        Files.write(cache.resolve("example.spv"), new byte[] {3, 2, 35, 7});
        if (!id.equals(GameFiles.cachedBuild(root.toFile()))) throw new AssertionError("legacy cache");
        String row = "\tg\tvertex\t1\tok\t1.0\t20\t";
        Files.write(cache.resolve("results.tsv"), Arrays.asList(
                "hash\tgroup\tstage\tstages_using\tstatus\tms\tspv_bytes\tresources",
                "0000000000000001" + row, "0000000000000002" + row,
                "0000000000000003" + row.replace("ok", "ok-retry"),
                "0000000000000004" + row.replace("ok", "timeout")));
        Files.write(cache.resolve("0000000000000001.spv"), new byte[4]);
        Files.write(cache.resolve("0000000000000003.spv"), new byte[]{3,2,35,7,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0});
        GameFiles.ShaderCheck check = GameFiles.checkShaders(root.toFile());
        if (check.total != 4 || check.missing != 1 || check.invalid != 1 || check.failed != 1)
            throw new AssertionError("partial shader cache");
        Files.write(cache.resolve("0000000000000002.spv"), new byte[20]);
        check = GameFiles.checkShaders(root.toFile());
        if (check.missing != 0 || check.invalid != 2) throw new AssertionError("bad SPIR-V header");
        Files.write(cache.resolve("results.tsv"), Arrays.asList(
                "hash\tgroup\tstage\tstages_using\tstatus\tms\tspv_bytes\tresources",
                "0000000000000003" + row));
        check = GameFiles.checkShaders(root.toFile());
        if (check.total != 1 || check.invalid + check.failed + check.missing != 0) throw new AssertionError("valid cache");
        Files.write(marker, Arrays.asList("same.nsp", id, "0 shaders"));
        if (GameFiles.cachedBuild(root.toFile()) != null) throw new AssertionError("bad shader count");
        Files.write(marker, Arrays.asList("same.nsp", id));
        if (GameFiles.cachedBuild(root.toFile()) != null) throw new AssertionError("incomplete record");
        System.out.println("PASS game discovery and legacy cache records");
    }
}
