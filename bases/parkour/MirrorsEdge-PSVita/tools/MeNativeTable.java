// Match the GOG 41238 UE3 name/function pairs to the reflected TdGame natives.
// @category UE3
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.mem.MemoryBlock;
import ghidra.program.model.symbol.SourceType;
import java.io.PrintWriter;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.Map;

public class MeNativeTable extends GhidraScript {
    private static ByteBuffer read(MemoryBlock block) throws Exception {
        byte[] data = new byte[Math.toIntExact(block.getSize())];
        if (block.getBytes(block.getStart(), data) != data.length)
            throw new IllegalStateException("Short read: " + block.getName());
        return ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN);
    }

    @Override
    public void run() throws Exception {
        if (!currentProgram.getExecutableSHA256().equalsIgnoreCase(
                "58de3df21f40e9953e00be92f7749097832bad02e5b657d8485cdb61f360a3dd"))
            throw new IllegalArgumentException("Expected GOG 41238 MirrorsEdge.exe");
        String[] args = getScriptArgs();
        Map<String, String> expected = new LinkedHashMap<>();
        for (String line : Files.readAllLines(Path.of(args[0]), StandardCharsets.UTF_8)) {
            if (!line.startsWith("TdGame,TdGame.")) continue;
            // Only the parameter column (after the first three) can contain commas.
            String[] fields = line.split(",", 4);
            String key = fields[1].substring("TdGame.".length()) + "exec" + fields[2];
            if (expected.put(key, fields[1] + "," + fields[2]) != null)
                throw new IllegalStateException("Duplicate function: " + key);
        }
        if (expected.size() != 469) throw new IllegalArgumentException("Incomplete native matrix");
        MemoryBlock text = currentProgram.getMemory().getBlock(".text");
        MemoryBlock strings = currentProgram.getMemory().getBlock(".rdata");
        MemoryBlock table = currentProgram.getMemory().getBlock(".data");
        ByteBuffer names = read(strings);
        ByteBuffer pairs = read(table);
        // A second table layout uses 12-byte entries. Its function
        // slots are zero in the PE and populated by CRT initializers:
        // mov eax, offset execFoo; mov [slot], eax.
        ByteBuffer instructions = read(text);
        Map<Integer, Integer> initialized = new HashMap<>();
        for (int i = 0; i + 10 <= instructions.limit(); i++) {
            if (instructions.get(i) != (byte)0xb8) continue;
            int target = instructions.getInt(i + 1);
            if (!text.contains(toAddr(Integer.toUnsignedLong(target)))) continue;
            int store = i + 5;
            // The compiler interleaves zeroing the adjustment words via ECX.
            if (instructions.getShort(store) == (short)0xc933) store += 2;
            while (store + 6 <= instructions.limit() && instructions.getShort(store) == 0x0d89)
                store += 6;
            if (store + 5 > instructions.limit() || instructions.get(store) != (byte)0xa3) continue;
            int slot = instructions.getInt(store + 1);
            if (table.contains(toAddr(Integer.toUnsignedLong(slot))))
                initialized.merge(slot, target, (a, b) -> a.equals(b) ? a : 0);
        }
        Map<String, String> matches = new LinkedHashMap<>();
        for (int i = 0; i + 8 <= pairs.limit(); i += 4) {
            monitor.checkCancelled();
            int off = pairs.getInt(i) - (int)strings.getStart().getOffset();
            if (off < 0 || off + 8 > names.limit() || names.getChar(off + 6) == 0 ||
                    names.getInt(off) != 0x006e0069 || names.getChar(off + 4) != 't') continue;
            int target = pairs.getInt(i + 4);
            boolean dynamic = target == 0;
            if (dynamic) target = initialized.getOrDefault((int)table.getStart().getOffset() + i + 4, 0);
            Address code = toAddr(Integer.toUnsignedLong(target));
            if (!text.contains(code)) continue;
            int end = off;
            while (end + 2 <= names.limit() && end - off < 512 && names.getChar(end) != 0) end += 2;
            if (end + 2 > names.limit() || names.getChar(end) != 0) continue;
            String symbol = new String(names.array(), off, end - off, StandardCharsets.UTF_16LE);
            String key = symbol.substring(4);
            if (!expected.containsKey(key)) continue;
            String origin = dynamic ? "initializer" : "static";
            if (matches.put(key, symbol + "," + table.getStart().add(i) + "," + code + "," + origin) != null)
                throw new IllegalStateException("Ambiguous registration: " + symbol);
            createLabel(code, symbol, true, SourceType.ANALYSIS);
            if (getInstructionAt(code) == null) disassemble(code);
            if (getFunctionAt(code) == null) createFunction(code, symbol);
        }
        try (PrintWriter out = new PrintWriter(Files.newBufferedWriter(Path.of(args[1])))) {
            out.println("class,function,registration,table_va,exec_va,origin");
            for (var entry : expected.entrySet())
                out.println(entry.getValue() + "," + matches.getOrDefault(entry.getKey(), ",,,"));
        }
        println("Unique registration matches: " + matches.size() + "/" + expected.size());
    }
}
