// Args: seeds.txt jumptables.txt. Creates functions at seed offsets, applies switch refs, fixes bodies.
import ghidra.app.script.GhidraScript;
import ghidra.app.cmd.function.CreateFunctionCmd;
import ghidra.app.cmd.disassemble.DisassembleCommand;
import ghidra.program.model.listing.*;
import ghidra.program.model.address.*;
import ghidra.program.model.symbol.*;
import java.nio.file.*;
import java.util.*;

public class Seed extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] a = getScriptArgs();
        long base = currentProgram.getImageBase().getOffset();
        FunctionManager fm = currentProgram.getFunctionManager();
        ReferenceManager rm = currentProgram.getReferenceManager();
        int made = 0;
        for (String line : Files.readAllLines(Paths.get(a[1]))) {
            String[] p = line.trim().split("\\s+");
            if (p.length < 2) continue;
            Address j = toAddr(base + Long.parseLong(p[0].substring(2), 16));
            if (getInstructionAt(j) == null) new DisassembleCommand(j, null, true).applyTo(currentProgram, monitor);
            for (int k = 1; k < p.length; k++) {
                Address t = toAddr(base + Long.parseLong(p[k].substring(2), 16));
                rm.addMemoryReference(j, t, RefType.COMPUTED_JUMP, SourceType.USER_DEFINED, 0);
                if (getInstructionAt(t) == null) new DisassembleCommand(t, null, true).applyTo(currentProgram, monitor);
                Function bogus = fm.getFunctionAt(t);
                if (bogus != null && !bogus.getBody().contains(j)) fm.removeFunction(t);
            }
        }
        for (String line : Files.readAllLines(Paths.get(a[0]))) {
            line = line.trim();
            if (line.isEmpty()) continue;
            Address t = toAddr(base + Long.parseLong(line.substring(2), 16));
            if (fm.getFunctionAt(t) != null) continue;
            if (getInstructionAt(t) == null) new DisassembleCommand(t, null, true).applyTo(currentProgram, monitor);
            if (getInstructionAt(t) == null) { println("cannot disassemble " + t); continue; }
            Function c = fm.getFunctionContaining(t);
            if (c != null) {
                // a called address inside another function body: split it out
                fm.removeFunction(c.getEntryPoint());
                createFunction(t, null);
                createFunction(c.getEntryPoint(), null);
            } else createFunction(t, null);
            made++;
        }
        for (Function f : fm.getFunctions(true)) {
            if (!f.isExternal()) CreateFunctionCmd.fixupFunctionBody(currentProgram, f, monitor);
        }
        // conservative gap fill: undefined 16-aligned start right after int3 padding or ret
        ghidra.program.model.mem.Memory mem = currentProgram.getMemory();
        for (ghidra.program.model.mem.MemoryBlock b : mem.getBlocks()) {
            if (!b.isExecute() || !b.isInitialized()) continue;
            for (Address t = b.getStart().add(16); t.compareTo(b.getEnd()) < 0; t = t.add(16)) {
                if (getInstructionContaining(t) != null || fm.getFunctionContaining(t) != null) continue;
                int prev = mem.getByte(t.subtract(1)) & 0xff;
                int cur = mem.getByte(t) & 0xff;
                if ((prev != 0xcc && prev != 0xc3) || cur == 0xcc || cur == 0) continue;
                new DisassembleCommand(t, null, true).applyTo(currentProgram, monitor);
                if (getInstructionAt(t) != null && createFunction(t, null) != null) made++;
            }
        }
        println("seeded " + made + ", total " + fm.getFunctionCount());
    }
}
