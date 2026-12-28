package io.github.p5rrecomp;

// ApplicationExitInfo constants in API 30–35. Keep the numeric reason in reports for newer systems.
final class ExitReasons {
    static boolean abnormal(int reason, int status) {
        if (reason == 2) return status == 4 || status == 5 || status == 6 || status == 7
                || status == 8 || status == 11 || status == 31;
        return reason >= 3 && reason <= 7;
    }

    static String label(int reason, int status) {
        switch (reason) {
            case 1: return "进程自行退出 / EXIT_SELF";
            case 2: return "信号终止 / SIGNAL " + status;
            case 3: return "系统内存压力回收 / LOW_MEMORY";
            case 4: return "应用异常 / CRASH";
            case 5: return "原生代码崩溃 / CRASH_NATIVE";
            case 6: return "应用无响应 / ANR";
            case 7: return "初始化失败 / INITIALIZATION_FAILURE";
            case 8: return "权限变更 / PERMISSION_CHANGE";
            case 9: return "资源占用过高 / EXCESSIVE_RESOURCE_USAGE";
            case 10: return "用户请求停止 / USER_REQUESTED";
            case 11: return "用户会话停止 / USER_STOPPED";
            case 12: return "依赖进程退出 / DEPENDENCY_DIED";
            case 13: return "其他 / OTHER";
            case 14: return "系统冻结进程 / FREEZER";
            case 15: return "应用状态改变 / PACKAGE_STATE_CHANGE";
            case 16: return "应用更新 / PACKAGE_UPDATED";
            default: return "原因未知 / UNKNOWN";
        }
    }
}
