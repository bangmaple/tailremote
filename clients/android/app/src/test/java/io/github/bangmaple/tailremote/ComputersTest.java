package io.github.bangmaple.tailremote;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertTrue;

import java.util.List;
import org.junit.Test;

public class ComputersTest {
    @Test
    public void keepsNameAndStarWhenTheTokenChanges() {
        // A plain address is what the first version saved.
        List<Computers.Computer> all = Computers.parse("http://10.0.0.5:7080/?token=old");
        assertEquals("10.0.0.5", all.get(0).name);
        assertEquals("10.0.0.5:7080", all.get(0).place());
        all.get(0).name = "My\tPC";
        all.get(0).favorite = true;
        all.get(0).setPref("touch", "direct");
        Computers.use(all, "https://desk.example.ts.net");
        Computers.use(all, "http://10.0.0.5:7080/?token=new");
        all = Computers.parse(Computers.format(all));
        assertEquals(2, all.size());
        assertEquals("http://10.0.0.5:7080/?token=new", all.get(0).address);
        assertEquals("My PC", all.get(0).name);
        assertTrue(all.get(0).favorite);
        assertEquals("direct", all.get(0).pref("touch"));
        assertEquals("desk", all.get(1).name);
    }
}
