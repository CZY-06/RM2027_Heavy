#!/usr/bin/env python3
"""验证电脑持续驱动面板协议、双向回包确认和失联时的撤销行为。"""
import csv
import io
import importlib.util
import sys
from pathlib import Path

source = Path(__file__).resolve().parents[3] / "Test/Chassis_Speed/Python/panel.py"
spec = importlib.util.spec_from_file_location("chassis_speed_panel", source)
panel = importlib.util.module_from_spec(spec)
spec.loader.exec_module(panel)


def record(kind, message):
    """按统一回归协议记录当前测试函数、源码位置和检查说明。"""
    import inspect
    frame = inspect.currentframe().f_back
    if frame.f_code.co_name == "check":
        frame = frame.f_back
    print(f"RMTEST\t{kind}\ttest_panel.py\t{frame.f_lineno}\t0\t{frame.f_code.co_name}\t{message}", flush=True)


def check(condition, message):
    """记录一次面板协议判断，失败时终止本模块。"""
    record("PASS" if condition else "FAIL", message)
    if not condition:
        raise AssertionError(message)


def sample(token, replies, state="L", ready=True, fresh=15, zeros=0):
    """创建板端完整 20 字段报告，轮速状态仅用于面板握手测试。"""
    return panel.Sample(token, replies, state, "none", ready, fresh, zeros,
                        [(0, 0, 0)] * 4)


def test_inputs():
    """不用显示器，模拟 Tk 空闲回调和窗口收到的键鼠事件。"""
    class IdleQueue:
        def __init__(self):
            self.callbacks = {}
            self.tick = 0

        def after(self, ms, callback):
            assert ms == 6
            self.tick += 1
            self.callbacks[self.tick] = callback
            return self.tick

        def after_cancel(self, timer):
            self.callbacks.pop(timer)

        def flush(self):
            for timer in list(self.callbacks):
                self.callbacks.pop(timer)()

    queue = IdleQueue()
    inputs = panel.InputMonitor(queue, lambda: None)
    check([inputs.keys[k] for k in "wsadqe"] == ["前进", "后退", "左平移", "右平移", "左旋", "右旋"],
          "六个键的面板标签与约定方向一致")
    for key in "WASDQE":
        inputs.key(key, True)
    inputs.key("x", True)
    check(inputs.held == set("wasdqe"), "六键可同时识别，忽略无关按键")
    inputs.key("W", False, (25, 501))
    inputs.key("w", True, (25, 501))
    queue.flush()
    check(inputs.held == set("wasdqe"), "长按产生的成对释放与按下不清除按住状态")
    inputs.key("w", False)
    queue.flush()
    check(inputs.held == set("asdqe"), "单键松开不影响其他按键")
    edges = []
    monitor = panel.InputMonitor(queue, lambda: None, lambda k, d: edges.append((k, d)))
    monitor.key("w", True, (25, 10))
    monitor.key("w", False, (25, 510))
    monitor.key("w", True, (25, 510))
    queue.flush()
    check(edges == [("w", True)], "同键同时标重复对不生成松键或第二次按下")
    monitor.key("w", False, (25, 700))
    monitor.key("w", True, (25, 702))
    check(edges[-2:] == [("w", False), ("w", True)], "不同时标的快速重新按下仍先发送真实释放")
    monitor.key("w", False, (25, 705))
    queue.flush()
    check(edges[-1] == ("w", False) and not monitor.held, "独立松开经短定时器送达")
    for button in (1, 2, 3, 4):
        inputs.mouse(button, True)
    inputs.mouse(1, False)
    check(inputs.held == set("asdqe") | {2, 3}, "鼠标独立松开，滚轮不被锁存")
    inputs.key("s", False)
    inputs.clear()
    queue.flush()
    check(not inputs.held and not inputs.pending, "失焦清除键鼠状态和未确认的松键")
    inputs.key("s", True)
    check(inputs.held == {"s"}, "切回窗口后可开始新一轮检查")


def test_drive_keys():
    """验证六方向、按键自动解锁、松键制动和输入冲突。"""
    for profile, enabled in (("SPEED1", ""), ("SPEED2", ""), ("SPEED3", ""), ("SPEED4", ""), ("SPEED5", "wsadqe")):
        for key, direction in zip("wsadqe", "FBJK__"):
            if key in "qe":
                direction = {"q": "Q", "e": "E"}[key]
            c = panel.Control(True)
            tx = []
            inputs = panel.DriveInputs(c, tx.append)
            def report(i, state):
                row = sample(i, i, state, state == "L")
                row.profile = profile
                return c.reply(row)
            report(1, "L")
            report(2, "L")
            inputs.change(key, True)
            result = panel.input_result(key, True, True, c, inputs)
            expected = "等待板端自动解锁" if key in enabled else "旧版固件仅观察"
            check(result == expected, "输入提示区分自动解锁和固件版本限制")
            if key not in enabled:
                check(c.op == "P" and inputs.owner is None, "本固件不支持的方向没有运动输出")
                check(report(3, "A") == panel.packet("P", 3), "旧版即使已解锁也只收到停止保持")
                continue
            check(c.pending == direction and c.op == "A", "方向键直接启动自动解锁握手")
            check(report(3, "L") == panel.packet("V", 3), "自动解锁使用固件对应的许可命令")
            check(report(4, "A") == panel.packet(direction, 4), "板端确认解锁后立即提交所按方向")
            check(report(5, direction) == panel.packet(direction, 5), "按住时按报告序号持续续期方向")
            inputs.change("mouse-F", False)
            check(c.op == direction and not tx, "普通鼠标松开不影响键盘持有的方向")
            inputs.change(key, False)
            check(tx == [panel.packet("R")] and c.op == "D", "释放持有方向立即请求减速")
            report(6, "L")
            report(7, "L")
            inputs.change(key, True)
            report(8, "L")
            report(9, "A")
            inputs.change("mouse-F", True)
            if key in "qe":
                check(c.op in ("1", "2", "3", "4") and not inputs.blocked,
                      "前后与旋转方向允许组合驱动")
            else:
                check(tx[-1] == panel.packet("X") and c.op == "P", "同轴鼠标与键盘输入触发急停")
            inputs.change("mouse-F", False)
            report(10, "L")
            check(c.op == "P", "冲突后仍按住的键不能自动重启")

    c = panel.Control(True)
    tx = []
    inputs = panel.DriveInputs(c, tx.append)
    def ready_report(i, state="L"):
        row = sample(i, i, state, state == "L")
        row.profile = "SPEED5"
        return c.reply(row)
    ready_report(1)
    ready_report(2)
    inputs.change("q", True)
    check(ready_report(3) == panel.packet("V", 3), "Q 首次按下自动解锁")
    inputs.change("q", False)
    check(tx == [panel.packet("X")] and c.pending is None, "板端确认前松开会取消待启动方向")
    check(ready_report(4) == panel.packet("P", 4), "取消后不会在解锁状态自动补发方向")
    ready_report(5, "A")
    inputs.change("e", True)
    check(c.op == "E", "板端已处于解锁等待时按 E 直接开始右旋")

    c = panel.Control(True)
    tx = []
    inputs = panel.DriveInputs(c, tx.append)
    def combined_report(i, state="L"):
        row = sample(i, i, state, state == "L")
        row.profile = "SPEED5"
        return c.reply(row)
    combined_report(1)
    combined_report(2)
    inputs.change("w", True)
    inputs.change("q", True)
    check(c.pending == "1" and not inputs.blocked, "W 与 Q 同时按下合成为前进左旋")
    check(combined_report(3) == panel.packet("V", 3), "组合方向通过同一自动解锁握手")
    check(combined_report(4, "A") == panel.packet("1", 4), "板端解锁后收到组合操作码")
    combined_report(5, "1")
    inputs.change("q", False)
    check(c.op == "F" and not tx, "松开 Q 后保持 W 前进，不停车")
    check(combined_report(6, "1") == panel.packet("F", 6), "组合转单轴期间保持方向直到板端确认切换")
    combined_report(7, "F")
    inputs.change("w", False)
    check(tx == [panel.packet("R")], "最后一个运动键松开后请求停车")

    inputs.change("w", True)
    inputs.change("s", True)
    check(inputs.blocked and c.op == "P", "同一平移轴的相反按键仍触发停止")


def main():
    """交叉验证 CRC、报告解析、持续按住运动、松键和每报告确认。"""
    record("STEP", "本机键鼠输入显示")
    test_inputs()
    test_drive_keys()
    record("STEP", "电脑报告与 CRC 协议")
    check(panel.packet("A", 0x12345678) == bytes.fromhex("a54112345678a32c"),
          "操作、报告序号大端编码和 CRC16 与板端样例一致")
    fields = ["SPEED1", "123", "4", "L", "none", "1", "15", "0"] + ["0", "0", "0"] * 4
    check(panel.Sample.parse((",".join(fields) + "\r\n").encode("ascii")).ready,
          "20 字段完整报告可以解析")
    try:
        panel.Sample.parse(b"SPEED1,short\n")
        valid = False
    except (ValueError, IndexError):
        valid = True
    check(valid, "截断或字段数错误的报告被拒绝")

    legacy = panel.Sample.parse(",".join(fields).encode())
    row = next(csv.DictReader([panel.CSV_HEADER, legacy.csv_row(0)]))
    check(row["RR_current"] == row["fault_id"] == "" and row["RR_cmd"] == "0",
          "旧版缺失字段留空，仍保留原始零指令")
    combined_fields = ["SPEED5", "124", "9", "1", "none", "0", "15", "0"] + ["0"] * 26
    check(panel.Sample.parse((",".join(combined_fields) + "\n").encode()).state == "1",
          "SPEED5 能解析前进加左旋组合状态")
    if len(sys.argv) > 1:
        record("STEP", "读入 C 专项实际生成的两条停机报告")
        first, padded = Path(sys.argv[1]).read_bytes().splitlines(keepends=True)
        stalled = panel.Sample.parse(first)
        check(stalled.profile == "SPEED5" and stalled.csv_row(0).split(",")[1] == "SPEED5",
              "新固件与日志明确标注 SPEED5")
        check(panel.Sample.parse(first.replace(b"SPEED5", b"SPEED2")).profile == "SPEED2",
              "保留读取旧版 SPEED2 的能力")
        check(stalled.fault[:3] == (4, -330, -3) and "右后 4" in stalled.fault_text(),
              "停机快照定位到右后轮，保留清零前的目标和反馈")
        check(stalled.wheels[3] == (0, 0, 0, 0, 18) and stalled.fault[3] == -7200
              and stalled.fault[4:] == (-487, 18), "实时数据、最近计算指令和反馈电流互相独立")
        for reason in (b"continuity", b"overcurrent"):
            check(panel.Sample.parse(first.replace(b"stall", reason)).fault == stalled.fault,
                  "编码器异常和反馈过流均保留单轮快照")
        check(len(padded) == 129 and panel.Sample.parse(padded).fault == stalled.fault,
              "报告补空格后仍能正确读取快照")
        row = next(csv.DictReader([panel.CSV_HEADER, stalled.csv_row(0)]))
        check(row["fault_id"] == "4" and row["fault_current"] == "-487"
              and row["RR_current"] == "0" and row["fault_temp"] == "18", "CSV 快照和实时数据正确对齐")
        observe = panel.Control(False)
        check(observe.reply(stalled) == panel.packet("P", stalled.token), "读取停机快照不会触发运动")
        for bad in (first.split(b",4,-330,")[0], first.replace(b",4,-330,", b",5,-330,"),
                    first.replace(b",L,stall,", b",F,stall,")):
            try:
                panel.Sample.parse(bad)
            except ValueError:
                check(True, "拒绝截断快照、无效轮位或错误的运动状态")
            else:
                check(False, "错误的快照被接受")

    record("STEP", "主机串口收发轨迹记录原始帧、报告序号和写入长度")
    port, trace = io.BytesIO(), io.StringIO()
    probe = sample(1234, 9)
    panel.write_traced(port, panel.packet("P", 1234), trace, 5.0, probe, 2)
    panel.write_traced(port, panel.packet("X"), trace)
    rx, stop = csv.DictReader((panel.LINK_HEADER + trace.getvalue()).splitlines())
    check(port.getvalue() == panel.packet("P", 1234) + panel.packet("X"), "记录时保持串口字节顺序与内容")
    check(rx["rx_token"] == rx["tx_token"] == "1234" and rx["lines"] == "2"
          and rx["replies"] == "9" and rx["bytes_written"] == "8", "回包关联同批报告与发送长度")
    check(stop["op"] == "X" and not stop["rx_token"] and stop["event"] == "input", "异步停止与遥测回包单独标记")

    record("STEP", "电脑回包握手、自动解锁和方向控制")
    control = panel.Control(True)
    check(control.reply(sample(1, 0)) == panel.packet("P", 1), "初次报告只发送停止保持")
    check(control.reply(sample(2, 1)) == panel.packet("P", 2) and control.link,
          "只有回包计数增加后确认双向串口")
    control.press("F")
    check(control.reply(sample(3, 2)) == panel.packet("P", 3), "旧版自动解锁路径已关闭")
    record("STEP", "持续按住和松键减速")
    control = panel.Control(True)
    def walk(token, state="L"):
        """构造连续回包的 SPEED5 报告。"""
        frame = sample(token, token - 1, state, state == "L")
        frame.profile = "SPEED5"
        return frame

    control.reply(walk(1))
    control.reply(walk(2))
    control.press("B")
    check(control.reply(walk(3)) == panel.packet("V", 3), "SPEED5 自动解锁发送板端就绪解锁命令")
    check(control.reply(walk(4, "A")) == panel.packet("B", 4), "后退键等待解锁期间持续保持请求")
    check(control.reply(walk(5, "B")) == panel.packet("B", 5), "按住时持续后退")
    check(control.release() == panel.packet("R"), "松开立即请求受控停车")
    check(control.reply(walk(6, "D")) == panel.packet("H", 6), "减速时仅维持通信")
    control.press("F")
    check(control.op == "D" and control.reply(walk(7, "D")) == panel.packet("H", 7),
          "减速时再次按住方向也不能恢复驱动")
    check(control.stop() == panel.packet("X") and control.reply(walk(8, "D")) == panel.packet("P", 8),
          "急停直接清零，不再维持制动")
    check(control.reply(walk(9)) == panel.packet("P", 9), "停车后等待人工重新解锁")
    control.press("F")
    check(control.reply(sample(10, 9)) == panel.packet("P", 10), "报告版本改变时撤销许可")
    print("电脑面板协议检查完成")


if __name__ == "__main__":
    main()
