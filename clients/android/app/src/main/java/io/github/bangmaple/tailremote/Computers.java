package io.github.bangmaple.tailremote;

import java.net.URI;
import java.util.ArrayList;
import java.util.List;

/** The saved computers, newest first, as text: one line each with address, star and name. */
final class Computers {
    private Computers() {}

    static final class Computer {
        String address;
        String name;
        boolean favorite;
        /** What this phone asks the page to use, as "key=value,key=value". A missing key means "as last used". */
        String prefs = "";

        Computer(String address) {
            this.address = address;
            String host = URI.create(address).getHost();
            name = host.matches("[0-9.]+|\\[.*") ? host : host.split("\\.")[0];
        }

        String pref(String key) {
            for (String pair : prefs.split(",")) {
                if (pair.startsWith(key + "=")) return pair.substring(key.length() + 1);
            }
            return "";
        }

        void setPref(String key, String value) {
            StringBuilder next = new StringBuilder();
            for (String pair : prefs.split(",")) {
                if (!pair.isEmpty() && !pair.startsWith(key + "=")) next.append(pair).append(',');
            }
            if (!value.isEmpty()) next.append(key).append('=').append(value);
            prefs = next.toString().replaceAll(",$", "");
        }

        /** This computer's choices over the ones for all computers. */
        String defaultsScript(String global) {
            Computer all = new Computer(address);
            all.prefs = global;
            for (String pair : prefs.split(",")) {
                int at = pair.indexOf('=');
                if (at > 0) all.setPref(pair.substring(0, at), pair.substring(at + 1));
            }
            return all.defaultsScript();
        }

        /** The preferences as the object web/app.js reads. Only known words pass. */
        String defaultsScript() {
            StringBuilder values = new StringBuilder();
            for (String pair : prefs.split(",")) {
                if (!pair.matches("(touch=(mouse|direct))|((dataSaver|audio|hud)=(true|false))|((bitrate|fpsCap|maxHeight)=[0-9]{1,4})|(lang=(en|vi))|(theme=light)|(preset=(game|desktop))")) continue;
                String[] kv = pair.split("=");
                String value = kv[0].equals("touch") || kv[0].equals("lang") || kv[0].equals("theme") || kv[0].equals("preset") ? "'" + kv[1] + "'" : kv[1];
                values.append(kv[0]).append(':').append(value).append(',');
            }
            return values.length() == 0 ? "" : "window.tailremoteDefaults={" + values + "};";
        }

        /** Another page on the same host. The token stays out: these pages are for the tailnet. */
        String page(String path) {
            return Address.origin(address) + path;
        }

        /** Host and port only, because the address may hold a token. */
        String place() {
            return URI.create(address).getAuthority();
        }
    }

    static List<Computer> parse(String text) {
        List<Computer> all = new ArrayList<>();
        for (String line : text.split("\n")) {
            String[] parts = line.split("\t", 4);
            String address = Address.parse(parts[0]);
            if (address == null) continue;
            Computer computer = new Computer(address);
            if (parts.length >= 3) {
                computer.favorite = parts[1].equals("1");
                computer.name = parts[2];
                if (parts.length == 4) computer.prefs = parts[3];
            }
            all.add(computer);
        }
        return all;
    }

    static String format(List<Computer> all) {
        StringBuilder text = new StringBuilder();
        for (Computer computer : all) {
            text.append(computer.address).append('\t').append(computer.favorite ? '1' : '0').append('\t')
                    .append(computer.name.replaceAll("\\s", " ")).append('\t')
                    .append(computer.prefs).append('\n');
        }
        return text.toString();
    }

    /** Puts the computer first. A known one keeps its name and star, but takes the new token. */
    static void use(List<Computer> all, String address) {
        Computer computer = new Computer(address);
        for (Computer known : all) {
            if (Address.sameOrigin(known.address, address)) {
                computer.name = known.name;
                computer.favorite = known.favorite;
                computer.prefs = known.prefs;
            }
        }
        all.removeIf(known -> Address.sameOrigin(known.address, address));
        all.add(0, computer);
    }
}
