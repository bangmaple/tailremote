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

        Computer(String address) {
            this.address = address;
            String host = URI.create(address).getHost();
            name = host.matches("[0-9.]+|\\[.*") ? host : host.split("\\.")[0];
        }

        /** Host and port only, because the address may hold a token. */
        String place() {
            return URI.create(address).getAuthority();
        }
    }

    static List<Computer> parse(String text) {
        List<Computer> all = new ArrayList<>();
        for (String line : text.split("\n")) {
            String[] parts = line.split("\t", 3);
            String address = Address.parse(parts[0]);
            if (address == null) continue;
            Computer computer = new Computer(address);
            if (parts.length == 3) {
                computer.favorite = parts[1].equals("1");
                computer.name = parts[2];
            }
            all.add(computer);
        }
        return all;
    }

    static String format(List<Computer> all) {
        StringBuilder text = new StringBuilder();
        for (Computer computer : all) {
            text.append(computer.address).append('\t').append(computer.favorite ? '1' : '0').append('\t')
                    .append(computer.name.replaceAll("\\s", " ")).append('\n');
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
            }
        }
        all.removeIf(known -> Address.sameOrigin(known.address, address));
        all.add(0, computer);
    }
}
