// Define C strings at referenced addresses in non-exec initialized blocks; optional arg: rename map (hexoff name [sig]) relative to image base.
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.*;
import ghidra.program.model.mem.*;
import ghidra.program.model.address.*;
import ghidra.program.model.symbol.*;
import ghidra.program.model.data.*;
import java.nio.file.*;
import java.util.*;

public class DefStrings extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        Memory mem = currentProgram.getMemory();
        Listing L = currentProgram.getListing();
        ReferenceManager rm = currentProgram.getReferenceManager();
        int made = 0;
        for (MemoryBlock b : mem.getBlocks()) {
            if (b.isExecute() || !b.isInitialized()) continue;
            AddressIterator it = rm.getReferenceDestinationIterator(new AddressSet(b.getStart(), b.getEnd()), true);
            while (it.hasNext()) {
                Address a = it.next();
                Data d = L.getDataAt(a);
                if (d != null && d.isDefined() && !(d.getDataType() instanceof Undefined)) continue;
                int n = 0;
                boolean ok = true;
                while (n < 1024) {
                    int c = mem.getByte(a.add(n)) & 0xff;
                    if (c == 0) break;
                    if (c < 0x20 && c != '\n' && c != '\t' || c >= 0x7f) { ok = false; break; }
                    n++;
                }
                if (!ok || n < 1) continue;
                try {
                    L.clearCodeUnits(a, a.add(n), false);
                    L.createData(a, new TerminatedStringDataType(), n + 1);
                    made++;
                } catch (Exception e) { }
            }
        }
        println("strings " + made);
        if (args.length > 0) {
            long base = currentProgram.getImageBase().getOffset();
            int rn = 0;
            for (String line : Files.readAllLines(Paths.get(args[0]))) {
                line = line.trim();
                if (line.isEmpty() || line.startsWith("#")) continue;
                String[] p = line.split("\\s+", 2);
                Address a = toAddr(base + Long.parseUnsignedLong(p[0].replace("0x", ""), 16));
                String nm = p[1].trim();
                Function f = getFunctionAt(a);
                try {
                    if (f != null) f.setName(nm, SourceType.USER_DEFINED);
                    else {
                        Symbol s = getSymbolAt(a);
                        if (s != null) s.setName(nm, SourceType.USER_DEFINED);
                        else createLabel(a, nm, true);
                    }
                    rn++;
                } catch (Exception e) { println("rename fail " + line + ": " + e); }
            }
            println("renamed " + rn);
        }
    }
}
