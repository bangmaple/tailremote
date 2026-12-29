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
        all.get(0).setPref("hud", "true");
        all.get(0).setPref("audio", "alert(1)");
        Computers.use(all, "https://desk.example.ts.net");
        Computers.use(all, "http://10.0.0.5:7080/?token=new");
        all = Computers.parse(Computers.format(all));
        assertEquals(2, all.size());
        assertEquals("http://10.0.0.5:7080/?token=new", all.get(0).address);
        assertEquals("My PC", all.get(0).name);
        assertTrue(all.get(0).favorite);
        assertEquals("direct", all.get(0).pref("touch"));
        assertEquals("window.tailremoteDefaults={touch:'direct',hud:true,};", all.get(0).defaultsScript());
        assertEquals("window.tailremoteDefaults={fpsCap:60,touch:'direct',hud:true,};",
                all.get(0).defaultsScript("fpsCap=60,touch=mouse"));
        assertEquals("http://10.0.0.5:7080/agents/", all.get(0).page("/agents/"));
        assertEquals("desk", all.get(1).name);
    }
}
