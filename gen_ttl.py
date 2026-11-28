#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Ronald Summers and contributors
# Writes fm1player.ttl for the cores found in a directory (*.fm1core, sorted: the plugin lists them in the same
# order, and the Firmware port's value is the index).   gen_ttl.py OUT.ttl CORES_DIR
import os, sys
# the plugin version, from VERSION (X.Y.Z: LV2 has no major version, so X must stay 0 or the LV2 minor/micro
# versions below would not order the releases; the CI checks that a release tag vX.Y.Z matches it)
version = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "VERSION")).read().strip()
major, minor, micro = (int(n) for n in version.split("."))
out_path, cdir = sys.argv[1], (sys.argv[2] if len(sys.argv) > 2 else "cores")
ids = sorted(f[:-len(".fm1core")] for f in os.listdir(cdir) if f.endswith(".fm1core")) if os.path.isdir(cdir) else []
if not ids:
    ids = ["none"]
HEAD = """@prefix lv2:   <http://lv2plug.in/ns/lv2core#> .
@prefix atom:  <http://lv2plug.in/ns/ext/atom#> .
@prefix midi:  <http://lv2plug.in/ns/ext/midi#> .
@prefix doap:  <http://usefulinc.com/ns/doap#> .
@prefix rdfs:  <http://www.w3.org/2000/01/rdf-schema#> .
@prefix urid:  <http://lv2plug.in/ns/ext/urid#> .

<urn:fm1player:lv2>
    a lv2:Plugin , lv2:InstrumentPlugin ;
    doap:name "FM1Player" ;
    lv2:minorVersion %d ;
    lv2:microVersion %d ;
    doap:license <https://www.gnu.org/licenses/gpl-3.0.html> ;
    rdfs:comment "Plays FM-1 firmware cores (FM1VST *.fm1core modules) as an LV2 instrument: pick the firmware with the Firmware port; the knobs and buttons are ports." ;
    lv2:requiredFeature urid:map ;
    lv2:optionalFeature lv2:hardRTCapable ;
    lv2:port [
        a lv2:InputPort , atom:AtomPort ;
        atom:bufferType atom:Sequence ;
        atom:supports midi:MidiEvent ;
        lv2:index 0 ; lv2:symbol "midi_in" ; lv2:name "MIDI in" ;
    ] , [
        a lv2:OutputPort , lv2:AudioPort ;
        lv2:index 1 ; lv2:symbol "out_l" ; lv2:name "Out L" ;
    ] , [
        a lv2:OutputPort , lv2:AudioPort ;
        lv2:index 2 ; lv2:symbol "out_r" ; lv2:name "Out R" ;
    ]"""
ports = []   # (symbol, name, default, min, max, extra)
ports.append(("level", "Level", "0.7", "0", "1", ""))
sp = " , ".join('[ rdfs:label "%s" ; rdf:value %d ]' % (n, i) for i, n in enumerate(ids))
ports.append(("firmware", "Firmware", "0", "0", str(len(ids) - 1), "lv2:portProperty lv2:integer , lv2:enumeration ;\n        lv2:scalePoint " + sp + " ;"))
ports.append(("notes", "Notes as keys", "0", "0", "1", "lv2:portProperty lv2:integer , lv2:toggled ;"))
for s, n in [("select", "Select"), ("k1", "Knob 1"), ("k2", "Knob 2"), ("k3", "Knob 3"), ("k4", "Knob 4"), ("algorithm", "Algorithm"), ("presets", "Presets")]:
    ports.append((s, n, "64", "0", "127", "lv2:portProperty lv2:integer ;"))
for s in ["FX", "SEL", "ENV", "LFO", "EDIT", "GLO", "HOME", "SAVE", "ARP", "SEQ", "PLAY", "REC", "OCT-", "OCT+"]:
    ports.append(("btn_" + s.lower().replace("-", "_dn").replace("+", "_up"), "Btn " + s, "0", "0", "1", "lv2:portProperty lv2:integer , lv2:toggled ;"))
# Port groups: one zynthian page of 4 controls each, in this order (lv2:displayPriority sorts the controls: zynthian
# shows the groups in the order of their first control). The port indexes and symbols stay as they are.
GROUPS = [
    ("main", "Main", ["firmware", "select", "presets", "algorithm"]),
    ("knobs", "Knobs", ["k1", "k2", "k3", "k4"]),
    ("mode", "Mode", ["btn_fx", "btn_sel", "btn_env", "btn_lfo"]),
    ("edit", "Edit", ["btn_edit", "btn_glo", "btn_home", "btn_save"]),
    ("play", "Play", ["btn_arp", "btn_seq", "btn_play", "btn_rec"]),
    ("keys", "Keys", ["btn_oct_dn", "btn_oct_up", "notes", "level"]),
]
group_of, priority = {}, {}
order = [p for _, _, syms in GROUPS for p in syms]
assert sorted(order) == sorted(p[0] for p in ports), "every control port in one group"
for g, _, syms in GROUPS:
    for p in syms:
        group_of[p] = g
        priority[p] = len(order) - order.index(p)
out = (HEAD % (minor, micro)).replace("@prefix urid", "@prefix rdf:   <http://www.w3.org/1999/02/22-rdf-syntax-ns#> .\n@prefix pg:    <http://lv2plug.in/ns/ext/port-groups#> .\n@prefix urid")
for i, (s, n, d, lo, hi, extra) in enumerate(ports):
    out += " , [\n        a lv2:InputPort , lv2:ControlPort ;\n        lv2:index %d ; lv2:symbol \"%s\" ; lv2:name \"%s\" ;\n        lv2:default %s ; lv2:minimum %s ; lv2:maximum %s ;\n        pg:group <urn:fm1player:lv2#grp_%s> ; lv2:displayPriority %d ;\n%s    ]" % (3 + i, s, n, d, lo, hi, group_of[s], priority[s], ("        " + extra + "\n") if extra else "")
out += " .\n"
for g, name, _ in GROUPS:
    out += '\n<urn:fm1player:lv2#grp_%s>\n    a pg:Group ;\n    lv2:symbol "%s" ;\n    rdfs:label "%s" .\n' % (g, g, name)
open(out_path, "w").write(out)
print(len(ports) + 3, "ports,", len(ids), "firmware(s):", ", ".join(ids))
