// Usage: DecompAll.java <out.c> [nidmap.txt|-] [addrfilter.txt|-]
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import ghidra.program.model.address.*;
import java.io.*;
import java.nio.file.*;
import java.util.*;

public class DecompAll extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] a = getScriptArgs();
        String outPath = a[0];
        Map<String, String> nids = new HashMap<>();
        if (a.length > 1 && !a[1].equals("-")) {
            for (String line : Files.readAllLines(Paths.get(a[1]))) {
                String[] p = line.trim().split("\\s+");
                if (p.length == 2) nids.put(p[0], p[1]);
            }
        }
        Set<Long> filter = null;
        if (a.length > 2 && !a[2].equals("-")) {
            filter = new HashSet<>();
            for (String line : Files.readAllLines(Paths.get(a[2]))) {
                line = line.trim();
                if (!line.isEmpty()) filter.add(Long.parseUnsignedLong(line.replace("0x", ""), 16));
            }
        }
        SymbolTable st = currentProgram.getSymbolTable();
        int renamed = 0;
        List<Symbol> all = new ArrayList<>();
        st.getAllSymbols(true).forEach(all::add);
        for (Symbol s : all) {
            String n = s.getName();
            int h = n.indexOf('#');
            if (h <= 0) continue;
            String nm = nids.get(n.substring(0, h));
            if (nm == null) continue;
            try { s.setName(nm, SourceType.USER_DEFINED); renamed++; } catch (Exception e) { }
        }
        // thunk functions pick up the external names automatically; force-rename leftovers
        for (Function f : currentProgram.getFunctionManager().getFunctions(true)) {
            String n = f.getName();
            int h = n.indexOf('#');
            if (h > 0 && nids.containsKey(n.substring(0, h))) {
                try { f.setName(nids.get(n.substring(0, h)), SourceType.USER_DEFINED); renamed++; } catch (Exception e) { }
            }
        }
        println("renamed " + renamed);

        DecompInterface di = new DecompInterface();
        DecompileOptions opt = new DecompileOptions();
        di.setOptions(opt);
        di.toggleCCode(true);
        di.toggleSyntaxTree(true);
        di.setSimplificationStyle("decompile");
        di.openProgram(currentProgram);
        try (PrintWriter w = new PrintWriter(new FileWriter(outPath))) {
            int n = 0;
            for (Function f : currentProgram.getFunctionManager().getFunctions(true)) {
                if (f.isExternal() || f.isThunk()) continue;
                long off = f.getEntryPoint().getOffset() - currentProgram.getImageBase().getOffset();
                if (filter != null && !filter.contains(off) && !filter.contains(f.getEntryPoint().getOffset())) continue;
                DecompileResults r = di.decompileFunction(f, 120, monitor);
                w.println("// ==== " + f.getName() + " @ 0x" + Long.toHexString(off) + " (size " + f.getBody().getNumAddresses() + ")");
                if (r != null && r.decompileCompleted()) w.println(r.getDecompiledFunction().getC());
                else w.println("// decompile failed: " + (r == null ? "null" : r.getErrorMessage()));
                n++;
            }
            println("decompiled " + n);
        }
        di.dispose();
    }
}
