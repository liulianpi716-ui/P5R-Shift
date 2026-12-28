package io.github.p5rrecomp;

public class ExitReasonsTest {
    public static void main(String[] args) {
        for (int reason : new int[]{3,4,5,6,7})
            if (!ExitReasons.abnormal(reason, 0)) throw new AssertionError(reason);
        for (int reason : new int[]{0,1,2,8,9,10,11,12,13,14,15,16,99})
            if (ExitReasons.abnormal(reason, 0)) throw new AssertionError(reason);
        if (ExitReasons.abnormal(2,9) || !ExitReasons.abnormal(2,11)
                || !ExitReasons.abnormal(2,6) || ExitReasons.abnormal(2,15))
            throw new AssertionError("signals");
        if (ExitReasons.label(2,9).contains("内存") || ExitReasons.label(10,0).contains("崩溃"))
            throw new AssertionError("ambiguous exits");
        System.out.println("exit classifications OK");
    }
}
