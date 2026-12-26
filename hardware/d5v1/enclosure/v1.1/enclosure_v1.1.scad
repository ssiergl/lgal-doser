// SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
// SPDX-License-Identifier: CC-BY-NC-SA-4.0

// =====================================================================
//  LGAL Doser 5 - enclosure for board d5v1 v1.1
//  Based on the flat enclosure v15 (board v1.0). New for v1.1:
//   - 65 mm high; the pumps sit low, their tube nipples overhang the bottom by ~8 mm
//   - one U-shaped board upright behind the motors, components facing the back wall; the
//     motor cables run over its top edge to the pump plugs
//   - the board slides in from the top into guide slots and stands on blocks 4 mm above the
//     floor, the lid holds it down (no screws)
//   - barrel jack and RJ45 point down into a niche behind pump 3 that is open to the back
//     and to the bottom; the niche passes through the notch of the board
//   - reset/setup button pressed with a paper clip through the back wall
//   - DS3231 RTC module upside down in a pocket at the left side wall, held only at its corners
//   - printable: walls, ribs, lips and tabs are at least 2 mm thick; the back wall is 3 mm
//     (it warped on the first print), the inside is the same as with 2.5 mm
//   - status light in the front under pump 3, narrow side margins, no level sensors
//   - removable front plate: the pumps are screwed to it on the bench, then it slides in from
//     the top; it covers the whole front, the joint is a seam on the sides and the bottom
//  Three parts: base, front plate (with the pumps) + lid (smooth, no openings, stackable).
//  Material: PA12 (MJF), M3 heat-set inserts for the lid screws.
//
//  Coordinates (OpenSCAD, right-handed):
//   X: seen from the front, positive to the RIGHT; pump 1 is on the left
//   Y = 0 at the inside of the front panel, positive to the back
//   Z = 0 at the outside of the floor
//  Board (KiCad top view = view from the back): X = mb_xr - (x - 100), Z = mb_z1 - (y - 100)
//
//  Output:  part = "base" | "plate" | "lid" | "plug" | "assembly"
//  Rendered with OpenSCAD 2026.10.11 (manifold backend), checked for collisions against the
//  board, its parts (also while sliding in) and the motors. First printed in PA12 (MJF); the clip
//  ribs, the lid rim and the screws from below into the front plate came after that print.
// =====================================================================

part = "assembly";
$fn = 48;

// ---------- General ----------
wall     = 2.5;
back_t   = 3;           // back wall, thicker against warping (MJF); grows outwards
floor_t  = 3;
front_t  = 2.5;
lid_t    = 2.5;
corner_r = 4;           // radius of the vertical outside edges
chamfer  = 0.8;         // chamfer at the top edge of the lid and the bottom edge
height   = 65;          // outside, with the lid
z_top    = height - lid_t;

// ---------- Pumps (Kamoer KPHM100-ST, data sheet 2.3.1) ----------
pump_pitch   = 55;      // head incl. tube connectors 50 mm + 5 mm gap
pump_x       = [for (i = [-2:2]) 150 + i * pump_pitch];
pump_z       = 35;      // motor centre; flange bottom at z 14, nipple tips ~8 mm below the floor
motor_w      = 42;
motor_len    = 50.5;
pump_cut     = 30.3;
// The Kamoer drawing shows the mounting plate FROM THE BACK (motor side), so the hole
// pattern and the rotation are mirrored for the front view.
pump_cut_rot = 22;      // as in the drawing (from the back), counter-clockwise
pump_hole_d  = 3.5;
pump_holes   = [[-15.5, 15.5], [17.5, 8.5], [-17.5, -8.5], [15.5, -15.5]];  // as in the drawing (from the back)

// ---------- Removable front plate ----------
// The Kamoer mounting plates (42 x 41.9 x 7 mm) have blind holes without a thread in their front
// face (cut M3 with a tap first), and the screws go in from the front beside the head; in the enclosure the lower ones
// cannot be reached. So the pumps are screwed to the front plate on the bench, and the plate
// with the pumps then slides in from the top. It covers the whole front including the ends of
// the side walls and the floor, so the joint is a seam on the sides and the bottom, not on the
// front. Legs on its back edges carry a groove that slides over a tongue on the inside of each
// side wall and on the floor; the lid holds it down and is screwed into two columns on it.
fp_clr  = 0.2;          // clearance in the joint
leg_t   = 4;            // thickness of the legs (side legs in X, bottom leg in Z)
leg_d   = 7;            // depth of the legs behind the plate
tg_h    = 1.5;          // how far the tongues stand out of the side walls and the floor
tg_y    = [2.5, 4.5];   // tongues behind the plate (front and back web of the groove >= 2 mm)
led_gap = 9;            // half width of the gap in the bottom leg and the floor tongue at the status light

// ---------- Inside ----------
side_margin = 7.5;                               // margin beside the outer pumps
in_x0 = pump_x[0] - motor_w/2 - side_margin;
in_x1 = pump_x[4] + motor_w/2 + side_margin;

// ---------- Board d5v1 v1.1 (205 x 50 mm, KiCad outline x 100..305, y 100..150) ----------
// U shape: notch x 167.5..207.5 from y 127 to the bottom edge, centred behind pump 3.
pcb_t  = 1.6;
mb_xr  = 237.5;                // KiCad x 100 (right edge seen from the front)
mb_xl  = mb_xr - 205;          // KiCad x 305
mb_z0  = floor_t + 4;          // bottom edge on support blocks, 4 mm above the floor (water)
mb_z1  = mb_z0 + 50;           // top edge
mb_y   = motor_len + 6;        // solder side; 6 mm behind the motors for solder joints and cables
comp_h = 26;                   // components on the back side (drivers with heat sink 25 mm)
in_y1  = mb_y + pcb_t + comp_h + 1;
function MB(p) = [mb_xr - (p[0] - 100), mb_z1 - (p[1] - 100)];
notch_x0 = MB([207.5, 0])[0];  notch_x1 = MB([167.5, 0])[0];
notch_z1 = MB([0, 127])[1];

// ---------- Guide slots for the board (left and right edge) ----------
slot_d   = 2;                  // the board edge reaches 2 mm into the slot (2.5 mm free on the board)
slot_clr = 0.2;                // clearance at the edge and on each side of the board
lip_t    = 2;                  // lips in front of and behind the board
rib_t    = 2;                  // rib behind the board edge, joined to the back wall
lead_in  = 3;                  // chamfer at the top of the slots
lead_lip = 1.2;                 // the lips keep 1.2 mm at their top edge (MJF: walls >= 0.8 mm)
// support blocks under the bottom edge (the slots have their bottom at the same height)
sup_x = [70, 105, 190, 215];
sup_l = 8;

// ---------- Lid: tabs that hold the board down (between the pump plugs) ----------
tab_x = [MB([136.5, 0])[0], MB([239.8, 0])[0], MB([272, 0])[0]];
tab_w = 6;

// ---------- Niche: open to the back and to the bottom, through the notch ----------
nw     = 2;                     // wall thickness of the niche
n_x0   = notch_x0 + 0.5 + nw;   // inside
n_x1   = notch_x1 - 0.5 - nw;
n_y0   = motor_len + 2.5;       // front of the niche (inside)
n_ztop = MB([0, 128.5])[1] - 0.6;  // top of the ceiling, 0.6 mm under the jack faces
n_z1   = n_ztop - nw;           // ceiling (inside)
// Cut-outs in the ceiling for the plugs; check them against the assembled board.
comp_y = mb_y + pcb_t;          // component side
dc_x0  = MB([204.6, 0])[0];  dc_x1 = MB([192.3, 0])[0];          // barrel jack J1 (axis at KiCad x 198.3)
dc_y0  = comp_y - 0.5;       dc_y1 = comp_y + 12;
eth_x0 = MB([188.7, 0])[0];  eth_x1 = MB([172.6, 0])[0];          // RJ45 on the USR-ES1 (J7/J8)
eth_y0 = comp_y + 9;         eth_y1 = in_y1 - 0.01;

// ---------- Reset/setup button: pin hole in the back wall with guide tube and plug ----------
btn      = MB([292, 143]);     // SW1
btn_h    = 10.4;               // button height above the board (Multimec 3FTH9)
btn_hole_d = 3;                // for a paper clip
btn_cb_d = 7;  btn_cb_h = 1.2; // counterbore outside for the plug
btn_tube_d = 7;                // 2 mm wall around the pin hole
btn_tube_y = comp_y + btn_h + 3;     // tube ends ~3 mm above the plunger
plug_fit = 0.15;               // oversize of the plug (press fit in TPU)

// ---------- RTC module (DS3231 + AT24C32, ZS-042 type, measured about 38.3 x 21.7 mm) ----------
// Stands upright in a pocket at the left side wall, battery holder towards the wall, the 6-pin
// angled header at the bottom: its pins and the plug of the cable to J10 point down. Both long
// edges carry parts in the middle (IC leads about 1 mm from the edge, the battery holder
// overhangs one edge by about 1 mm), so the module is held only at its four corners: it stands in
// two short channels at the bottom corners, and two forks on the lid catch the top corners; both
// also stop the board sideways. Two flat webs from the side wall close the pocket at the front and
// the back, the back one flush with the lid screw column. Check on the first print.
rtc_w     = 22;                // board width (measured about 21.7)
rtc_l     = 38.5;              // board length (measured about 38.3)
rtc_t     = 1.6;
rtc_bat   = 8;                 // battery holder below the board (measured 8 mm at the spring)
rtc_bat_w = 23;                // battery holder width, overhangs one long edge by about 1 mm
rtc_chip  = 4.5;               // highest part on the chip side: the bent pins of the header
rtc_xb    = in_x0 + rtc_bat + 1;    // battery side of its board (1 mm air to the side wall)
rtc_xc    = rtc_xb + rtc_t;         // chip side of its board
rtc_yc    = in_y1 - 7 - rtc_bat_w/2 - 1;   // centre of its board: back web flush with the lid screw column
rtc_z0    = z_top - 0.5 - rtc_l;    // stands on the channel floors, 0.5 mm under the lid
rtc_clr   = 0.3;               // clearance around the board
rtc_grip  = 1.5;               // channels and forks hold 1.5 mm of each corner
rtc_hold  = 5;                 // height of the channels and forks
rtc_xo    = rtc_xc + rtc_clr + 2;   // outside of the channels (2 mm lips)
rtc_cable_y = [61, 77];        // opening in the left guide rib for the cable to J10 (behind the board)
rtc_cable_h = 10;

// ---------- Status light in the front, under pump 3 ----------
led_x = pump_x[2];
led_z = 8;
led_d = 8;

// ---------- Screws ----------
ins_d = 4.0;  ins_h = 6.5;  scr_d = 3.4;   // heat-set insert M3x5.7 (e.g. ruthex RX-M3x5.7): hole 4.0 mm, depth >= 6 mm
csk_d = 6.6;                                // countersunk head M3 (90 degrees)

// ---------- Lid screws: 6 columns and the 2 clip ribs ----------
col_w = 7;
cx0 = in_x0 + col_w/2;  cx1 = in_x1 - col_w/2;
cols_base  = [[cx0, leg_d + fp_clr + col_w/2], [cx1, leg_d + fp_clr + col_w/2],   // behind the side legs
              [cx0, in_y1 - col_w/2], [cx1, in_y1 - col_w/2]];
cols_plate = [[(pump_x[1] + pump_x[2]) / 2, col_w/2],      // on the front plate, between pump 2 and 3
              [(pump_x[2] + pump_x[3]) / 2, col_w/2]];     // between pump 3 and 4
// The plate columns also take a screw from below (M3 x 10 countersunk through the floor and the
// floor tongue, insert from below in the plate above its groove): they hold the front plate to the
// floor in the middle, where the lid alone only holds it down.
plate_ins_z = floor_t + tg_h + 0.3;   // bottom of the insert holes = top of the floor groove

// ---------- DIN rail clip (35 x 47 mm, holes 3.2 mm, 20 mm apart) ----------
// M3 screws through the clips into M3 nuts on the inside. The upper holes are at the height of
// the drivers (heat sinks 25 mm, only 2 mm from the back wall), so the holes sit in the gaps
// between the drivers of pumps 2/3 and 4/5 (about 11 mm between the heat sinks); therefore the
// clips are not quite symmetric. They end flush with the top of the lid.
// At each clip a rib runs on the back wall from the floor to the lid. The nuts sit in hex nests
// in its front face, so the weight of the device pulls them against the rib (an insert pressed
// in from the outside would be pulled out the way it went in); an insert on top takes a lid
// screw. The ribs also stiffen the back wall, which warped on the first print. In front of them
// lie only low parts (100 uF capacitor, R-78E, ESP kit, at most about 14 mm high: about 5 mm
// air), and the heat sinks pass beside them when the board slides in.
din_x = [94, 197.3];
din_z = [height - 38, height - 18];
din_d = 3.4;
din_rib = 8;                    // width and depth of the ribs
din_nut_af = 5.5 + 0.3;         // nest for an M3 nut (5.5 mm across flats, 2.4 mm high)
din_nut_h  = 2.6;
cols_rib = [for (x = din_x) [x, in_y1 - din_rib/2]];
cols = concat(cols_base, cols_plate, cols_rib);

// ---------- Lid: rim along the inside of the back wall ----------
// The back wall warped on the first print. A rim under the lid lies against the inside of its top
// edge between the corner columns, the guide ribs and the clip ribs and keeps the edge straight; a
// chamfer at its bottom guides an edge that bows inwards. It ends 2 mm above the board.
rim_t   = 2;
rim_h   = 3.5;
rim_clr = 0.2;                  // to the back wall
rim_gap = 0.5;                  // to the columns and ribs at its ends

// ---------- Floor ----------
drain_y  = 12;                                   // right behind the bottom leg of the front plate, under each motor
drain_d_out = 3;  drain_d_in = 8;  drain_h = 1;   // straight part at the bottom, no sharp rim
// Rubber feet: the tube nipples overhang the bottom by ~8 mm, so feet of at least 10 mm,
// or the device stands at the edge of a shelf.
foot_d = 10.5;  foot_h = 1;
foot_in = 7.5;                                   // centre from the outside edges, in the corners
feet = [for (x = [in_x0 - wall + foot_in, in_x1 + wall - foot_in],
             y = [foot_in, in_y1 + back_t - foot_in]) [x, y]];   // the front ones behind the seam

// =====================================================================
ox0 = in_x0 - wall;   ox1 = in_x1 + wall;
oy0 = -front_t;       oy1 = in_y1 + back_t;
module box(x0,y0,z0,x1,y1,z1) { translate([x0,y0,z0]) cube([x1-x0, y1-y0, z1-z0]); }
module rbox(x0,y0,z0,x1,y1,z1,r) {
    hull() for (x = [x0 + r, x1 - r], y = [y0 + r, y1 - r])
        translate([x, y, z0]) cylinder(r = r, h = z1 - z0);
}

module pump_cutout(px) {
    translate([px, 0.5, pump_z]) rotate([90,0,0]) {
        // mirrored: drawing from the back -> front view
        rotate([0,0,-pump_cut_rot]) translate([-pump_cut/2, -pump_cut/2, 0]) cube([pump_cut, pump_cut, front_t + 1]);
        for (h = pump_holes) translate([-h[0], h[1], 0]) cylinder(d = pump_hole_d, h = front_t + 1);
    }
}

module shell() {
    hull() {
        rbox(ox0 + chamfer, oy0 + chamfer, 0, ox1 - chamfer, oy1 - chamfer, 0.01, corner_r - chamfer);
        rbox(ox0, oy0, chamfer, ox1, oy1, z_top, corner_r);
    }
}

// guide slot for a board edge at X = xe; s = +1 when the board lies to the right of the edge
module guide(xe, s) {
    ya = mb_y - slot_clr - lip_t;   yb = mb_y + pcb_t + slot_clr + lip_t;
    difference() {
        union() {
            // rib from the front lip to the back wall
            box(min(xe - s * slot_clr, xe - s * (slot_clr + rib_t)), ya, 0.5,
                max(xe - s * slot_clr, xe - s * (slot_clr + rib_t)), in_y1 + 0.01, z_top);
            // lips
            box(min(xe - s * slot_clr, xe + s * slot_d), ya, 0.5,
                max(xe - s * slot_clr, xe + s * slot_d), yb, z_top);
        }
        // slot with a lead-in at the top
        box(min(xe - s * slot_clr, xe + s * (slot_d + 1)), mb_y - slot_clr, mb_z0,
            max(xe - s * slot_clr, xe + s * (slot_d + 1)), mb_y + pcb_t + slot_clr, z_top + 1);
        hull() {
            box(min(xe - s * slot_clr, xe + s * (slot_d + 1)), mb_y - slot_clr, z_top - lead_in,
                max(xe - s * slot_clr, xe + s * (slot_d + 1)), mb_y + pcb_t + slot_clr, z_top - lead_in + 0.01);
            box(min(xe - s * slot_clr, xe + s * (slot_d + 1)), ya + lead_lip, z_top,
                max(xe - s * slot_clr, xe + s * (slot_d + 1)), yb - lead_lip, z_top + 0.01);
        }
    }
}

// pocket for the RTC module at the left side wall: two webs, channels at the bottom corners
function rtc_eb(s) = rtc_yc - s * (rtc_bat_w/2 + 1);       // web face beside the battery holder
function rtc_ep(s) = rtc_yc - s * (rtc_w/2 + rtc_clr);     // web face at the board
module rtc_pocket() {
    for (s = [1, -1]) {
        eb = rtc_eb(s);  ep = rtc_ep(s);  eg = ep + s * (rtc_clr + rtc_grip);
        // flat web from the side wall to the outside of the channels (room for the battery holder)
        box(in_x0 - 0.01, min(eb, eb - s * 2), 0.5, rtc_xo, max(eb, eb - s * 2), z_top);
        // channel at the bottom corner, with a 45 degree support under it and a lead-in at the top
        difference() {
            union() {
                box(rtc_xb - rtc_clr - 2, min(eb, eg), rtc_z0 - 2, rtc_xo, max(eb, eg), rtc_z0 + rtc_hold);
                hull() {
                    box(rtc_xb - rtc_clr - 2, min(eb, eg), rtc_z0 - 2, rtc_xo, max(eb, eg), rtc_z0 - 1.99);
                    box(rtc_xb - rtc_clr - 2, min(eb, eb + s * 0.01), rtc_z0 - 2 - abs(eg - eb), rtc_xo, max(eb, eb + s * 0.01), rtc_z0 - 1.99);
                }
            }
            box(rtc_xb - rtc_clr, min(ep, eg + s), rtc_z0, rtc_xc + rtc_clr, max(ep, eg + s), z_top);
            hull() {
                box(rtc_xb - rtc_clr, min(ep, eg + s), rtc_z0 + rtc_hold - 1.5, rtc_xc + rtc_clr, max(ep, eg + s), rtc_z0 + rtc_hold - 1.49);
                box(rtc_xb - rtc_clr - 1, min(ep, eg + s), rtc_z0 + rtc_hold, rtc_xc + rtc_clr + 1, max(ep, eg + s), rtc_z0 + rtc_hold + 0.01);
            }
        }
    }
}
// forks on the lid that catch the top corners of the RTC module
module rtc_forks() {
    for (s = [1, -1]) {
        e0 = rtc_eb(s) + s * 0.2;  ep = rtc_ep(s);  eg = ep + s * (rtc_clr + rtc_grip);
        difference() {
            box(rtc_xb - rtc_clr - 2, min(e0, eg), z_top - rtc_hold, rtc_xo, max(e0, eg), z_top + 0.01);
            box(rtc_xb - rtc_clr, min(ep, eg + s), z_top - rtc_hold - 1, rtc_xc + rtc_clr, max(ep, eg + s), z_top + 1);
            hull() {
                box(rtc_xb - rtc_clr, min(ep, eg + s), z_top - rtc_hold + 1.5, rtc_xc + rtc_clr, max(ep, eg + s), z_top - rtc_hold + 1.51);
                box(rtc_xb - rtc_clr - 1, min(ep, eg + s), z_top - rtc_hold - 0.01, rtc_xc + rtc_clr + 1, max(ep, eg + s), z_top - rtc_hold);
            }
        }
    }
}

// ---------- Front plate and its joint ----------
// the front plate part of the shell: the front and, at the side walls, the rounded corners up to
// where they end (y = oy0 + corner_r), so the seam lies on the flat side face and neither part
// gets a thin wedge along it
module front_cut() {
    box(ox0 - 1, oy0 - 1, -1, ox1 + 1, 0, z_top + 1);
    box(ox0 - 1, oy0 - 1, -1, in_x0, oy0 + corner_r, z_top + 1);
    box(in_x1, oy0 - 1, -1, ox1 + 1, oy0 + corner_r, z_top + 1);
}
function side_x(s) = s > 0 ? in_x0 : in_x1;                         // inner face of the left / right wall
module fp_legs() {
    for (s = [1, -1]) let(xw = side_x(s))
        box(min(xw + s * fp_clr, xw + s * (fp_clr + leg_t)), -0.01, floor_t,
            max(xw + s * fp_clr, xw + s * (fp_clr + leg_t)), leg_d, z_top);
    difference() {
        box(in_x0 + fp_clr, -0.01, floor_t, in_x1 - fp_clr, leg_d, floor_t + leg_t);
        box(led_x - led_gap, -1, floor_t - 1, led_x + led_gap, leg_d + 1, floor_t + leg_t + 1);
    }
    for (c = cols_plate) box(c[0] - col_w/2, -0.01, floor_t + leg_t - 0.01, c[0] + col_w/2, col_w, z_top);
}
module fp_grooves() {   // open at the bottom, so the plate slides down over the tongues
    for (s = [1, -1]) let(xw = side_x(s))
        box(min(xw - s, xw + s * (tg_h + 0.3)), tg_y[0] - fp_clr, floor_t - 1,
            max(xw - s, xw + s * (tg_h + 0.3)), tg_y[1] + fp_clr, z_top + 1);
    box(in_x0 - 1, tg_y[0] - fp_clr, floor_t - 1, in_x1 + 1, tg_y[1] + fp_clr, floor_t + tg_h + 0.3);
}
module tongues() {
    for (s = [1, -1]) let(xw = side_x(s))
        box(min(xw - s * 0.01, xw + s * tg_h), tg_y[0], floor_t - 0.01,
            max(xw - s * 0.01, xw + s * tg_h), tg_y[1], z_top);
    difference() {
        box(in_x0 - 0.01, tg_y[0], floor_t - 0.01, in_x1 + 0.01, tg_y[1], floor_t + tg_h);
        box(led_x - led_gap, tg_y[0] - 1, floor_t - 1, led_x + led_gap, tg_y[1] + 1, floor_t + tg_h + 1);
    }
}

module front_plate() {
    difference() {
        union() {
            intersection() { shell(); front_cut(); }
            fp_legs();
        }
        fp_grooves();
        // pumps
        for (px = pump_x) pump_cutout(px);
        // status light
        translate([led_x, 0.5, led_z]) rotate([90,0,0]) cylinder(d = led_d, h = front_t + 1);
        // inserts for the lid screws
        for (c = cols_plate) translate([c[0], c[1], z_top - ins_h]) cylinder(d = ins_d, h = ins_h + 1);
        // inserts for the screws from below
        for (c = cols_plate) translate([c[0], c[1], plate_ins_z - 0.01]) cylinder(d = ins_d, h = ins_h + 0.01);
        // clearance for these screws below the inserts: the floor groove (2.4 mm) is narrower than M3
        for (c = cols_plate) translate([c[0], c[1], floor_t - 1]) cylinder(d = scr_d, h = plate_ins_z - floor_t + 1);
    }
}

module niche_walls() {
    // front, sides and ceiling; they pass through the notch of the board
    box(n_x0 - nw, n_y0 - nw, 0, n_x1 + nw, n_y0, n_ztop);
    box(n_x0 - nw, n_y0 - nw, 0, n_x0, oy1 - 0.5, n_ztop);
    box(n_x1, n_y0 - nw, 0, n_x1 + nw, oy1 - 0.5, n_ztop);
    difference() {
        box(n_x0 - nw, n_y0 - nw, n_z1, n_x1 + nw, in_y1, n_ztop);
        box(dc_x0, dc_y0, n_z1 - 1, dc_x1, dc_y1, n_ztop + 1);
        box(eth_x0, eth_y0, n_z1 - 1, eth_x1, eth_y1, n_ztop + 1);
    }
}

module base() {
    difference() {
        union() {
            difference() { shell(); box(in_x0, 0, floor_t, in_x1, in_y1, z_top + 1); front_cut(); }
            tongues();
            guide(mb_xl, 1);
            guide(mb_xr, -1);
            for (x = sup_x) box(x - sup_l/2, mb_y - 1, 0.5, x + sup_l/2, mb_y + pcb_t + 1, mb_z0);
            niche_walls();
            rtc_pocket();
            // guide tube for the button
            translate([btn[0], btn_tube_y, btn[1]]) rotate([-90,0,0]) cylinder(d = btn_tube_d, h = in_y1 - btn_tube_y + 0.01);
            // lid screw columns
            for (c = cols_base)
                box(c[0] - col_w/2, c[1] - col_w/2, 0, c[0] + col_w/2, c[1] + col_w/2, z_top);
            // ribs at the DIN rail clips
            for (x = din_x) box(x - din_rib/2, in_y1 - din_rib, floor_t - 0.01, x + din_rib/2, in_y1 + 0.01, z_top);
        }
        // niche, open to the back and to the bottom
        box(n_x0, n_y0, -1, n_x1, oy1 + 1, n_z1);
        // button: pin hole through back wall and tube, counterbore for the plug
        translate([btn[0], btn_tube_y - 1, btn[1]]) rotate([-90,0,0]) cylinder(d = btn_hole_d, h = oy1 - btn_tube_y + 2);
        translate([btn[0], oy1 - btn_cb_h, btn[1]]) rotate([-90,0,0]) cylinder(d = btn_cb_d, h = btn_cb_h + 1);
        // inserts for the lid screws
        for (c = concat(cols_base, cols_rib)) translate([c[0], c[1], z_top - ins_h]) cylinder(d = ins_d, h = ins_h + 1);
        // DIN rail clip: M3 through holes in the back wall and the ribs, nut nests in the front of the ribs
        for (x = din_x, z = din_z) translate([x, in_y1 - din_rib - 1, z]) rotate([-90,0,0]) {
            cylinder(d = din_d, h = din_rib + back_t + 2);
            translate([0, 0, 1 - 0.01]) rotate([0,0,30]) cylinder(d = din_nut_af / cos(30), h = din_nut_h + 0.01, $fn = 6);
        }
        // cable opening for the RTC cable at the bottom of the left guide rib, behind the board
        box(mb_xl - slot_clr - rib_t - 0.1, rtc_cable_y[0], floor_t, mb_xl - slot_clr + 0.01, rtc_cable_y[1], floor_t + rtc_cable_h);
        // screws from below into the front plate columns: through the floor and its tongue, countersunk
        for (c = cols_plate) translate([c[0], c[1], 0]) {
            translate([0, 0, -1]) cylinder(d = scr_d, h = floor_t + tg_h + 2);
            translate([0, 0, -0.01]) cylinder(d1 = csk_d, d2 = scr_d, h = (csk_d - scr_d)/2 + 0.01);
        }
        // drain funnel under each pump
        for (px = pump_x) translate([px, drain_y, -0.01]) {
            cylinder(d = drain_d_out, h = drain_h + 0.02);
            translate([0, 0, drain_h]) cylinder(d1 = drain_d_out, d2 = drain_d_in, h = floor_t - drain_h + 0.02);
        }
        // rubber feet
        for (f = feet) translate([f[0], f[1], -0.01]) cylinder(d = foot_d, h = foot_h);
    }
}

module lid() {
    difference() {
        union() {
            hull() {
                rbox(ox0, oy0, z_top, ox1, oy1, z_top + lid_t - chamfer, corner_r);
                rbox(ox0 + chamfer, oy0 + chamfer, z_top + lid_t - 0.01, ox1 - chamfer, oy1 - chamfer, z_top + lid_t, corner_r - chamfer);
            }
            // tabs on the top edge of the board, in front of its components
            for (x = tab_x) box(x - tab_w/2, mb_y - 2.5, mb_z1 + 0.2, x + tab_w/2, mb_y + pcb_t - 0.1, z_top + 0.01);
            rtc_forks();
            lid_rim();
        }
        // countersunk screws
        for (c = cols) {
            translate([c[0], c[1], z_top - 1]) cylinder(d = scr_d, h = lid_t + 2);
            translate([c[0], c[1], z_top + lid_t - (csk_d - scr_d)/2]) cylinder(d1 = scr_d, d2 = csk_d, h = (csk_d - scr_d)/2 + 0.01);
        }
    }
}

module lid_rim() {
    yo = in_y1 - rim_clr;  zb = z_top - rim_h;
    spans = [[in_x0 + col_w, mb_xl - slot_clr - rib_t], [mb_xl - slot_clr, din_x[0] - din_rib/2],
             [din_x[0] + din_rib/2, din_x[1] - din_rib/2], [din_x[1] + din_rib/2, mb_xr + slot_clr],
             [mb_xr + slot_clr + rib_t, in_x1 - col_w]];
    for (s = spans) translate([s[0] + rim_gap, 0, 0]) rotate([90,0,90])
        linear_extrude(s[1] - s[0] - 2 * rim_gap)
            polygon([[yo - rim_t, z_top + 0.01], [yo, z_top + 0.01], [yo, zb + 1], [yo - 1, zb], [yo - rim_t, zb]]);
}
module plug() {   // plug for the button hole, TPU
    cylinder(d = btn_cb_d - 0.2, h = btn_cb_h);                         // head, flush in the counterbore
    translate([0,0,-0.81]) cylinder(d = btn_hole_d + plug_fit, h = 0.82); // pin, press fit
    translate([0,0,-1.2]) cylinder(d1 = btn_hole_d - 0.6, d2 = btn_hole_d + plug_fit, h = 0.4); // lead-in at its tip
}

// ---------- Preview ----------
module board_plate() {
    difference() {
        box(mb_xl, mb_y, mb_z0, mb_xr, mb_y + pcb_t, mb_z1);
        box(notch_x0, mb_y - 1, mb_z0 - 1, notch_x1, mb_y + pcb_t + 1, notch_z1);
    }
}
module rtc_module() {   // board, battery holder (23 mm, centre 23.5 mm from the header end), header and plug
    box(rtc_xb, rtc_yc - rtc_w/2, rtc_z0, rtc_xc, rtc_yc + rtc_w/2, rtc_z0 + rtc_l);
    translate([rtc_xb - rtc_bat, rtc_yc + 0.5, rtc_z0 + 23.5]) rotate([0,90,0]) cylinder(d = rtc_bat_w, h = rtc_bat);
    box(rtc_xc, rtc_yc - rtc_w/2 + 2.2, rtc_z0, rtc_xc + rtc_chip, rtc_yc + rtc_w/2 - 3.8, rtc_z0 + 2.7);
    box(rtc_xc + 2.4, rtc_yc - rtc_w/2 + 2.2, rtc_z0 - 20, rtc_xc + 5, rtc_yc + rtc_w/2 - 3.8, rtc_z0);
}
module boards_preview() {
    color("green", 0.7) board_plate();
    // space of the components (25 mm towards the back wall), barrel jack and USR-ES1
    color("lightgreen", 0.15) difference() {
        box(mb_xl + 2.5, comp_y, mb_z0, mb_xr - 2.5, comp_y + comp_h, mb_z1);
        box(notch_x0, comp_y - 1, mb_z0 - 1, notch_x1, comp_y + comp_h + 1, notch_z1 + 1);
        // only low parts (at most about 14 mm) in front of the ribs at the DIN rail clips
        for (x = din_x) box(x - din_rib/2, in_y1 - din_rib - 5, mb_z0 - 1, x + din_rib/2, in_y1, mb_z1 + 1);
    }
    color("black", 0.8) box(MB([203, 0])[0], comp_y, MB([0, 128.5])[1], MB([193.5, 0])[0], comp_y + 11, MB([0, 114])[1]);
    color("silver", 0.8) box(MB([192.2, 0])[0], comp_y + 8.5, MB([0, 128.5])[1], MB([169.2, 0])[0], comp_y + 24, MB([0, 100.1])[1]);
    // RTC module
    color("blue", 0.7) rtc_module();
}
module pumps_preview() {
    for (px = pump_x) color("silver", 0.7) {
        translate([px - motor_w/2, 0, pump_z - motor_w/2]) cube([motor_w, motor_len, 41.9]);
        translate([px - motor_w/2, -front_t - 33.9, pump_z - motor_w/2]) cube([motor_w, 33.9, 41.9]);
        for (dx = [-12, 12]) translate([px + dx, -front_t - 17, pump_z - motor_w/2 - 22]) cylinder(d = 5, h = 22);
    }
}

if (part == "base") base();
else if (part == "plate") translate([0, 0, front_t]) rotate([90,0,0]) front_plate();   // front face down
else if (part == "plug") translate([0,0,btn_cb_h]) rotate([180,0,0]) plug();
else if (part == "lid") translate([0, 0, -z_top]) lid();
else if (part == "assembly") {
    color("dimgray") base();
    color("slategray") front_plate();
    color("gray", 0.5) translate([0, 0, 25]) lid();
    boards_preview();
    pumps_preview();
}
