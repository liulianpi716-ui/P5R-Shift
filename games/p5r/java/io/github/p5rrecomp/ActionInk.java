package io.github.p5rrecomp;

import android.graphics.Path;

// 100-unit paths. Keep foreground ink independent of the backing and press tint.
final class ActionInk {
    static final Path UP = path(55,7,92,50,65,48,61,89,30,94,35,54,7,58);
    static final Path LEFT = path(6,54,40,16,60,12,29,53,51,83,30,88);
    static final Path BUBBLE = path(15,25,74,13,65,59,37,63,13,82,20,65,6,67);
    static final Path REPLY = path(38,43,94,38,85,74,78,74,83,90,61,77,32,79);
    static final Path HINT = path(18,21,85,10,73,76,49,76,22,93,27,78,7,81);
    static final Path FLASH = path(83,3,85,17,98,20,85,25,79,40,77,26,64,24,77,18);
    static final Path QUESTION = path(29,42,33,31,44,25,59,24,67,31,64,41,50,50,48,54,37,55,39,45,
            53,37,53,33,44,34,40,41);
    static final Path STATUS = path(17,20,92,9,81,80,6,91);
    static final Path SKILL = path(22,16,79,8,64,78,8,87);
    static final Path SWAP = path(52,60,77,56,77,48,94,60,73,75,75,67,49,71);
    static final Path RETURN = path(90,81,67,85,67,92,50,81,70,68,69,75,92,71);
    // Clip above the type, in the same 100-unit coordinates as the original atlas.
    static final Path NEXT_TYPE = path(0,33,12,38,23,40,25,46,26,42,36,44,36,46,
            55,51,54,53,61,55,63,59,67,56,100,67,100,100,0,100);
    static final Path BACK_TYPE = path(0,39,30,47,32,53,44,51,50,53,50,60,57,59,100,65,100,100,0,100);
    // Solid black joins between the bolt and the original lettering.
    static final Path NEXT_JOIN = path(19,23,52,29,91,48,87,61,96,64,90,82,84,81,79,92,2,69,10,35,22,38,25,38);
    static final Path BACK_JOIN = path(10,12,71,27,87,42,80,61,98,67,86,79,93,95,2,73,10,40,25,40,20,29);
    // Upper-left bolt. BACK uses the same outline turned through 180 degrees.
    static final Path ARROW = trace(422,27,1000,552,169,913,91,778,187,973,267,997,183,
            1305,500,1293,509,1063,352,1100,478,674,256,740,338,719,459);
    static final Path AUTO = new Path();
    static final Path RUSH_SWEEP = new Path();
    static final Path RUSH_GLINT = new Path();
    static final Path RUSH_WAKE = new Path();
    // Lettering stays upright and white while the ring turns.
    static final Path AUTO_LABEL = path(44,43,51,42,52,38,59,37,57,41,67,40,
            69,70,63,71,63,69,52,71,52,73,47,74);
    static {
        AUTO.moveTo(4,24);
        AUTO.lineTo(12,28);
        AUTO.cubicTo(17,20,24,16,33,15);
        AUTO.lineTo(40,15);
        AUTO.cubicTo(52,18,61,28,62,39);
        AUTO.lineTo(62,46);
        AUTO.cubicTo(61,57,52,66,41,69);
        AUTO.lineTo(32,69);
        AUTO.lineTo(21,64);
        AUTO.lineTo(30,53);
        AUTO.lineTo(36,59);
        AUTO.cubicTo(45,59,51,51,51,42);
        AUTO.cubicTo(51,33,45,27,36,27);
        AUTO.cubicTo(31,27,27,29,24,34);
        AUTO.lineTo(34,39);
        AUTO.lineTo(11,50);
        AUTO.close();
        // Local origin at the ring centre. The thick end follows the arrow.
        RUSH_SWEEP.moveTo(30,-8);
        RUSH_SWEEP.cubicTo(43,13,20,45,-18,32);
        RUSH_SWEEP.cubicTo(10,39,31,17,30,-8);
        RUSH_SWEEP.close();
        RUSH_WAKE.moveTo(36,-5);
        RUSH_WAKE.cubicTo(35,12,26,26,11,30);
        RUSH_WAKE.cubicTo(26,23,32,9,31,-3);
        RUSH_WAKE.close();
        RUSH_GLINT.moveTo(37,0);
        RUSH_GLINT.cubicTo(38,15,27,34,7,38);
        RUSH_GLINT.cubicTo(23,31,32,17,37,0);
        RUSH_GLINT.close();
        AUTO_LABEL.addPath(path(50,47,62,45,62,48,50,50));
        AUTO_LABEL.addPath(path(51,55,62,53,62,56,51,58));
        AUTO_LABEL.addPath(path(52,63,63,61,63,64,52,66));
        AUTO_LABEL.addPath(path(72,45,84,45,84,50,72,50));
        AUTO_LABEL.addPath(path(71,53,85,53,85,58,79,58,76,65,80,64,79,61,
                83,60,86,69,82,71,81,68,71,71,70,66,73,58,71,58));
        AUTO_LABEL.addPath(path(85,48,88,48,88,42,93,42,93,48,99,48,98,71,
                96,74,90,74,89,69,93,69,94,54,92,54,91,64,88,73,84,70,87,61,88,54,85,54));
        AUTO_LABEL.setFillType(Path.FillType.EVEN_ODD);
    }
    static final Path CARD = path(22,19,74,6,84,76,30,93);
    // Two-tone Arcana sun, with the lit half and the eye cut out.
    static final Path SUN = path(0,-30,4,-15,14,-20,12,-10,22,-11,15,-3,23,1,
            15,5,21,13,11,11,13,21,4,15,0,30,-4,15,-14,20,-12,10,-22,11,
            -15,3,-23,-1,-15,-5,-21,-13,-11,-11,-13,-21,-4,-15);
    static {
        SUN.addPath(path(0,-12,7,-10,11,-5,12,1,10,7,5,11,0,12,0,6,6,5,1,3));
        SUN.addPath(path(-10,-5,-2,-3,-4,0,-8,-1));
        SUN.addPath(path(2,-3,10,-5,8,-1,4,0));
        SUN.setFillType(Path.FillType.EVEN_ODD);
    }
    static final Path SPARK = path(15,35,19,45,30,46,20,53,17,65,12,54,3,52,12,46);
    static final Path GUN = path(4,23,9,23,10,19,14,19,14,23,74,23,76,19,82,19,
            82,24,90,21,87,29,91,38,97,40,87,44,83,50,84,57,94,86,91,89,63,89,
            64,82,58,65,39,65,33,59,32,48,12,48,12,43,4,43);
    static final Path STEEL = path(7,26,81,26,83,29,7,31);
    static final Path HOOK = path(31,56,39,45,46,30,60,20,58,13,44,13,24,21,
            42,6,61,4,69,10,69,24,54,38,65,33,76,34,86,40,84,28,76,16,
            89,23,96,38,93,52,82,66,85,49,72,43,53,51,43,65);
    static final Path FACET = path(46,44,51,33,62,25);
    static final Path COLLAR = path(23,59,33,46,49,59,39,71,31,70);
    static final Path CABLE = new Path();
    static {
        GUN.addPath(path(37,47,38,57,41,61,56,61,54,47,49,47,47,53,49,56,44,54,44,47));
        GUN.setFillType(Path.FillType.EVEN_ODD);
        STEEL.addPath(path(8,40,61,37,57,40,14,43));
        STEEL.addPath(path(62,33,66,32,63,39,59,39));
        STEEL.addPath(path(69,32,73,32,70,39,66,39));
        STEEL.addPath(path(76,32,80,32,77,39,73,39));
        STEEL.addPath(path(60,48,79,45,66,51,74,79));
        STEEL.addPath(path(79,55,89,82,69,85,70,81,84,80));
        FACET.addPath(path(54,46,72,38,80,43,71,41));
        FACET.addPath(path(29,54,34,52,44,60,41,65,38,60));
        FACET.addPath(path(26,58,32,60,37,68,30,63));
        FACET.addPath(path(46,11,59,9,64,14,58,12));
        CABLE.moveTo(32,64);
        CABLE.cubicTo(62,83,35,100,15,90);
        CABLE.cubicTo(-2,81,12,66,26,75);
        CABLE.cubicTo(40,85,66,99,87,75);
    }
    static {
        LEFT.addPath(path(48,51,76,13,94,10,70,49,90,78,69,83));
        QUESTION.addPath(path(36,59,48,58,46,68,34,69));
        STATUS.addPath(path(23,59,35,57,33,75,21,77));
        STATUS.addPath(path(42,45,54,43,51,72,39,74));
        STATUS.addPath(path(62,30,75,28,69,69,57,71));
        STATUS.setFillType(Path.FillType.EVEN_ODD);
    }

    private static Path path(float... p) {
        Path result = new Path();
        result.moveTo(p[0],p[1]);
        for (int i=2;i<p.length;i+=2) result.lineTo(p[i],p[i+1]);
        result.close();
        return result;
    }

    // Original image coordinates. The two crops have different pixel scales.
    private static Path trace(float x,float y,float side,float... p) {
        for (int i=0;i<p.length;i+=2) {
            p[i]=(p[i]-x)*100/side;
            p[i+1]=(p[i+1]-y)*100/side;
        }
        return path(p);
    }

    static final Path SHADOW = trace(70,15,206,104,196,143,93,268,46,228,183);
    static final Path STRIPE = trace(41,8,230,52,167,170,37,259,119,94,209);
    static final Path RUN = trace(70,15,206,
            102,64,98,68,97,73,94,77,98,77,97,84,101,80,104,89,106,86,111,88,111,98,106,105,
            91,102,87,96,82,98,81,102,88,107,104,112,111,112,121,100,140,108,
            144,117,123,136,124,143,164,163,170,171,171,162,168,150,157,152,
            140,139,141,136,159,125,178,140,187,154,189,163,199,156,217,166,
            225,176,226,158,213,154,205,144,195,135,207,141,219,143,232,141,239,137,
            228,137,217,134,205,127,220,130,230,129,246,124,255,123,
            249,114,240,110,229,110,213,112,200,111,187,106,173,98,160,98,139,81,
            153,77,174,95,178,87,156,70,127,72,130,65,119,70,116,65,112,63,
            112,60,105,63,101,62);
    static final Path HIDE = trace(41,8,230,
            247,167,235,161,217,158,205,151,196,142,211,149,227,150,
            243,147,254,148,246,139,236,135,217,134,202,130,189,121,178,113,166,108,155,105,144,104,130,107,133,99,123,105,
            115,100,114,97,108,99,103,98,104,100,98,105,96,111,94,114,98,114,
            97,121,101,117,104,125,105,121,114,125,114,141,
            119,153,116,175,105,187,111,187,116,183,121,187,122,172,130,161,
            130,154,140,162,125,177,128,185,140,187,160,185,161,179,169,176,
            178,179,176,185,184,184,186,173,181,171,179,164,176,163,182,156,183,141,
            182,134,191,150,203,160,217,165,232,165);
    static {
        HIDE.addPath(trace(41,8,230,145,118,159,120,165,124));
        HIDE.addPath(trace(41,8,230,171,114,193,127,214,139,201,136));
        RUN.addPath(trace(70,15,206,175,105,199,114,228,117,205,118,193,115));
        RUN.setFillType(Path.FillType.EVEN_ODD);
        HIDE.setFillType(Path.FillType.EVEN_ODD);
    }
}
