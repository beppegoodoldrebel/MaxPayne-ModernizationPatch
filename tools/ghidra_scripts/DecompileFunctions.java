// Decompile chosen functions to <output_dir>\<address>.c (creates a function where none is defined yet).
// Usage (headless): -postScript DecompileFunctions.java <output_dir> <hex address> [<hex address> ...]
// @category MaxPayneRE

import java.io.File;
import java.io.PrintWriter;
import java.nio.charset.StandardCharsets;

import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileOptions;
import ghidra.app.decompiler.DecompileResults;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;

public class DecompileFunctions extends GhidraScript {

    @Override
    protected void run() throws Exception {
        String[] args = getScriptArgs();
        File out = new File(args[0]);
        out.mkdirs();
        DecompInterface decomp = new DecompInterface();
        decomp.setOptions(new DecompileOptions());
        decomp.openProgram(currentProgram);
        for (int i = 1; i < args.length; i++) {
            Address a = toAddr(Long.parseLong(args[i].replace("0x", ""), 16));
            Function f = getFunctionContaining(a);
            if (f == null) {
                disassemble(a);
                f = createFunction(a, null);
            }
            if (f == null) {
                println("no function at " + a);
                continue;
            }
            DecompileResults r = decomp.decompileFunction(f, 120, monitor);
            try (PrintWriter w = new PrintWriter(new File(out, args[i].replace("0x", "") + ".c"), StandardCharsets.UTF_8)) {
                w.println("// " + f.getName() + " @ " + f.getEntryPoint());
                w.println(r.decompileCompleted() ? r.getDecompiledFunction().getC() : "// failed: " + r.getErrorMessage());
            }
        }
        decomp.dispose();
    }
}
