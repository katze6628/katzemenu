// Arg: table file lines "jmpOff tgt1 tgt2 ..." (offsets relative to image base).
// Adds computed-jump refs, deletes bogus functions created at targets / inside owners, fixes owner bodies.
import ghidra.app.script.GhidraScript;
import ghidra.app.cmd.function.CreateFunctionCmd;
import ghidra.app.cmd.disassemble.DisassembleCommand;
import ghidra.program.model.listing.*;
import ghidra.program.model.address.*;
import ghidra.program.model.symbol.*;
import java.nio.file.*;
import java.util.*;

public class FixSwitch extends GhidraScript {
    @Override
    public void run() throws Exception {
        long base = currentProgram.getImageBase().getOffset();
        FunctionManager fm = currentProgram.getFunctionManager();
        ReferenceManager rm = currentProgram.getReferenceManager();
        Set<Function> owners = new HashSet<>();
        int removed = 0;
        for (String line : Files.readAllLines(Paths.get(getScriptArgs()[0]))) {
            String[] p = line.trim().split("\\s+");
            if (p.length < 2) continue;
            Address j = toAddr(base + Long.parseLong(p[0].substring(2), 16));
            // owner = function containing the instruction preceding the jump
            Function owner = fm.getFunctionContaining(j);
            if (owner == null) { println("no owner for " + j); continue; }
            Instruction ins = getInstructionAt(j);
            if (ins == null) { disassemble(j); ins = getInstructionAt(j); }
            for (int k = 1; k < p.length; k++) {
                Address t = toAddr(base + Long.parseLong(p[k].substring(2), 16));
                Function bogus = fm.getFunctionAt(t);
                if (bogus != null && !bogus.equals(owner)) { fm.removeFunction(t); removed++; }
                if (getInstructionAt(t) == null) new DisassembleCommand(t, null, true).applyTo(currentProgram, monitor);
                rm.addMemoryReference(j, t, RefType.COMPUTED_JUMP, SourceType.USER_DEFINED, 0);
            }
            owners.add(owner);
        }
        for (int pass = 0; pass < 6; pass++) {
            for (Function o : owners) CreateFunctionCmd.fixupFunctionBody(currentProgram, o, monitor);
            // drop functions whose entry now lies inside an owner body (non-entry)
            List<Function> kill = new ArrayList<>();
            for (Function f : fm.getFunctions(true)) {
                for (Function o : owners) {
                    if (f.equals(o)) continue;
                    if (o.getBody().contains(f.getEntryPoint()) && rm.getReferencesTo(f.getEntryPoint()).hasNext()) {
                        boolean called = false;
                        for (Reference r : rm.getReferencesTo(f.getEntryPoint())) if (r.getReferenceType().isCall()) called = true;
                        if (!called) kill.add(f);
                    } else if (o.getBody().contains(f.getEntryPoint())) kill.add(f);
                }
            }
            if (kill.isEmpty()) break;
            for (Function f : kill) { fm.removeFunction(f.getEntryPoint()); removed++; }
        }
        for (Function o : owners) println("owner " + o.getName() + " body " + o.getBody().getNumAddresses());
        println("removed " + removed);
    }
}
