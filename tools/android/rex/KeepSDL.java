import java.io.*;
import java.util.*;
import org.jf.dexlib2.*;
import org.jf.dexlib2.iface.ClassDef;
import org.jf.dexlib2.immutable.ImmutableDexFile;

// Keep the precise SDL Java bridge that matches the user's native SDL build.
public final class KeepSDL {
    public static void main(String[] args) throws Exception {
        Opcodes op = Opcodes.forApi(29);
        List<ClassDef> classes = new ArrayList<>();
        for (ClassDef c : DexFileFactory.loadDexFile(new File(args[0]), op).getClasses()) {
            if (c.getType().startsWith("Lorg/libsdl/app/")) classes.add(c);
        }
        if (classes.size() != 46) throw new IOException("Unexpected SDL bridge version");
        DexFileFactory.writeDexFile(args[1], new ImmutableDexFile(op, classes));
    }
}
