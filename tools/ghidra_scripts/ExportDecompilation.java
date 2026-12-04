// Export the analysed program for offline study: decompiled C for every function,
// a function index and all defined strings with their references.
// Usage (headless): -postScript ExportDecompilation.java <output_dir>
// @category MaxPayneRE

import java.io.File;
import java.io.PrintWriter;
import java.nio.charset.StandardCharsets;

import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileOptions;
import ghidra.app.decompiler.DecompileResults;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.data.StringDataInstance;
import ghidra.program.model.listing.Data;
import ghidra.program.model.listing.DataIterator;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.FunctionIterator;
import ghidra.program.model.symbol.Reference;

public class ExportDecompilation extends GhidraScript {

    @Override
    protected void run() throws Exception {
        String[] args = getScriptArgs();
        File out = new File(args.length > 0 ? args[0] : "export");
        File funcDir = new File(out, "functions");
        funcDir.mkdirs();
        // Remove files from a previous export so renamed functions don't leave stale copies.
        File[] stale = funcDir.listFiles((dir, name) -> name.endsWith(".c"));
        if (stale != null) {
            for (File f : stale) {
                f.delete();
            }
        }

        DecompInterface decomp = new DecompInterface();
        decomp.setOptions(new DecompileOptions());
        decomp.openProgram(currentProgram);

        try (PrintWriter index = writer(new File(out, "functions.tsv"));
             PrintWriter all = writer(new File(out, "all.c"))) {
            index.println("address\tname\tsize\tcallers\tcallees");
            FunctionIterator it = currentProgram.getFunctionManager().getFunctions(true);
            while (it.hasNext() && !monitor.isCancelled()) {
                Function f = it.next();
                String addr = f.getEntryPoint().toString();
                index.printf("%s\t%s\t%d\t%d\t%d%n", addr, f.getName(), f.getBody().getNumAddresses(),
                        f.getCallingFunctions(monitor).size(), f.getCalledFunctions(monitor).size());
                if (f.isExternal() || f.isThunk()) {
                    continue;
                }
                DecompileResults res = decomp.decompileFunction(f, 120, monitor);
                String code = res.decompileCompleted()
                        ? res.getDecompiledFunction().getC()
                        : "/* decompilation failed: " + res.getErrorMessage() + " */\n";
                String text = "// ==== " + f.getName() + " @ " + addr + " ====\n" + code + "\n";
                all.print(text);
                try (PrintWriter w = writer(new File(funcDir, addr + "_" + f.getName().replaceAll("[<>:\"/\\\\|?*]", "_") + ".c"))) {
                    w.print(text);
                }
            }
        }

        try (PrintWriter strings = writer(new File(out, "strings.tsv"))) {
            strings.println("address\treferenced_from\tvalue");
            DataIterator data = currentProgram.getListing().getDefinedData(true);
            while (data.hasNext()) {
                Data d = data.next();
                if (!StringDataInstance.isString(d)) {
                    continue;
                }
                StringBuilder refs = new StringBuilder();
                for (Reference r : getReferencesTo(d.getAddress())) {
                    Function f = getFunctionContaining(r.getFromAddress());
                    if (refs.length() > 0) refs.append(',');
                    refs.append(f != null ? f.getName() : r.getFromAddress().toString());
                }
                String value = String.valueOf(d.getValue()).replace("\t", "\\t").replace("\n", "\\n").replace("\r", "\\r");
                strings.printf("%s\t%s\t%s%n", d.getAddress(), refs, value);
            }
        }
        decomp.dispose();
        println("Export written to " + out.getAbsolutePath());
    }

    private static PrintWriter writer(File f) throws Exception {
        return new PrintWriter(f, StandardCharsets.UTF_8);
    }
}
