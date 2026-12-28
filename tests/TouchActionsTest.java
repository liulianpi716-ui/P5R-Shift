package io.github.p5rrecomp;

public final class TouchActionsTest {
    private static void check(int page, int... actions) {
        long expected = 0;
        for (int action : actions) expected |= 1L << action;
        long actual = TouchActions.buttons(page, TouchActions.DEFAULT.clone());
        if (actual != expected)
            throw new AssertionError("page " + page + " expected " + expected + " got " + actual);
    }

    public static void main(String[] args) {
        check(11, 1, 11);
        check(12, 1, 11, 13);
        check(0x4000c, 9, 19, 24);
        check(14, 10, 50);
        check(17, 3, 4, 9, 10, 14);
        check(18, 3, 4, 9);
        for (int page : new int[]{19,20,21}) {
            check(page, 3, 4, 5, 6, 7, 8, 9, 10, 47, 48);
            check(page+3, 3, 4, 5, 6, 7, 8, 9, 10, 47, 48, 51);
            int[] icons = TouchActions.DEFAULT.clone();
            TouchActions.buttons(page+3,icons);
            if (icons[48] != 35+page-19) throw new AssertionError("alphabet target");
        }
        if (TouchActions.input(47)!=22 || TouchActions.input(48)!=18 ||
                TouchActions.input(49)!=10 || TouchActions.input(50)!=2 || TouchActions.input(51)!=12) throw new AssertionError("context inputs");
        check(15, 3, 4, 9, 10);
        check(16, 49, 11, 13);
        check(0x40010, 9, 19, 24);
        check(0x40000c, 1, 11, 13, 32);
        check(0x200000);
        check(0x200408, 20, 21, 22, 23, 25, 31);
        check(0x208408, 20, 21, 22, 23, 25, 31);
        if (!TouchActions.playing(31,0x208408) || TouchActions.playing(31,0x200408)
                || TouchActions.playing(24,0x208408) || TouchActions.playing(31,0xc0006)
                || !TouchActions.playing(24,0xc0006)) throw new AssertionError("auto mode");
        TouchActions.AutoMotion auto = new TouchActions.AutoMotion();
        auto.sync(true);
        if (auto.angle(32177,1050)!=0 || auto.angle(32282,1050)!=-36)
            throw new AssertionError("story auto must rotate from rest");
        auto.sync(true);
        if (auto.angle(32387,1050)!=-72) throw new AssertionError("page update reset the ring");
        auto.press();
        auto.sync(true);
        if (auto.running || auto.angle(32700,1050)!=0) throw new AssertionError("stale active flag");
        auto.sync(false);
        auto.press();
        if (auto.running) throw new AssertionError("wait for actual activation");
        TouchActions.BattleMotion rush = new TouchActions.BattleMotion();
        rush.sample(0x200408,0);
        if (rush.running) throw new AssertionError("manual battle");
        rush.sample(0x208408,90);
        if (!rush.running) throw new AssertionError("rush activation");
        if (rush.angle(90,TouchActions.BattleMotion.RUSH_PERIOD)!=0
                || rush.angle(180,TouchActions.BattleMotion.RUSH_PERIOD)!=-90)
            throw new AssertionError("rush speed");
        rush.sample(0x208000,180);
        if (!rush.running) throw new AssertionError("missing prompt ended rush");
        rush.cancel(200);
        rush.sample(0x208408,270);
        if (rush.running) throw new AssertionError("stale rush sample");
        rush.sample(0x208408,540);
        if (!rush.running) throw new AssertionError("real rush must override missed cancellation");
        rush.cancel(560);
        rush.sample(0x200408,630);
        rush.sample(0x208408,720);
        if (!rush.running) throw new AssertionError("rapid restart");
        rush.sample(0xc0006,810);
        if (rush.running) throw new AssertionError("story auto leaked into rush");
        check(0x206800, 3, 4, 26, 27);
        check(0x207000, 26, 27);
        check(0x2070c0, 5, 6, 26, 27);
        check(0x204000, 27);
        check(0x202000, 26);
        check(0x1040a,3,4,5,6,9,10,34,39);
        check(0x10621,7,8,9,10,17,18,36);
        check(0x10d22,5,6,7,8,9,10,17,18,36);
        check(0x400000c,1,11,13,46);
        check(0x400000b,1,11,46);
        check(0x4000004,0,1,11,12,13,14,15,16,33,46);
        check(0x404000c,9,19,24);
        check(0x440000c,1,11,13,32);
        check(0x100000c,1,9,11,13);
        check(0x200000c,1,11,13,43);
        check(0x204000c,9,19,24);
        check(0x100000c,1,9,11,13);
        check(0x80000c,1,11,13,41);
        check(2,0,1,11,12,13,14,15,16,33);
        check(7,3,4,8,9,10,42);
        check(8,3,4,5,6,7,8,9,10,38);
        check(0x10a09,3,4,5,6,7,8,9,10,35);
        check(0x1050c,3,4,7,8,9,10,37);
        check(0x1081a,3,4,5,6,9,10,40);
        check(0x240000c,1,11,13,32);
        TouchDeck.Key[] keys=TouchActions.layout(null,16f/9f,1,true);
        if (keys[16]!=keys[44]) throw new AssertionError("camera zoom must share one layout slot");
        if (keys[9].x!=.8142548f || keys[9].r!=.101f || keys[7].x!=.85161966f || keys[3].r!=.056f)
            throw new AssertionError("touch preset");
        if (TouchActions.input(46)!=9 || TouchActions.DEFAULT[46]!=21 ||
                keys[46]==keys[9] || keys[46].x!=keys[9].x || keys[46].y!=keys[9].y)
            throw new AssertionError("door layout / binding");
        if (keys[34]==keys[36] || keys[34].x==keys[36].x && keys[34].y==keys[36].y)
            throw new AssertionError("shared persona layout");
        for (int page:new int[]{2,3,4,7,8,14,16,17,18,19,22,23,24,0x10a09,0x1040a,0x10621,0x1050c,0x200000c}) {
            long visible=TouchActions.buttons(page,TouchActions.DEFAULT.clone());
            for(int i=33;i<keys.length;i++) if((visible & (1L<<i))!=0)
                for(int j=0;j<i;j++) if((visible & (1L<<j))!=0) {
                    TouchDeck.Key a=keys[i],b=keys[j];
                    if(Math.abs(a.x-b.x)*16/9<a.r+b.r && Math.abs(a.y-b.y)<a.r+b.r)
                        throw new AssertionError("page "+page+" overlap "+i+" / "+j);
                }
        }
        if (TouchActions.NAMES.length != TouchActions.DEFAULT.length) throw new AssertionError();
        for (int i=33;i<TouchActions.NAMES.length;i++)
            if (TouchActions.input(i)>=33) throw new AssertionError();
        System.out.println("TouchActionsTest passed");
    }
}
