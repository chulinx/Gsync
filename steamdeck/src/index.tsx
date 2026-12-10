import { ButtonItem, PanelSection, PanelSectionRow, staticClasses } from "@decky/ui";
import { callable, definePlugin, toaster } from "@decky/api";
import { useEffect, useState } from "react";
import { FaGamepad } from "react-icons/fa";

interface Status {
  running: boolean;
  pid: number;
  ui: boolean;
}

const getStatus = callable<[], Status>("get_status");
const startService = callable<[], Status>("start_service");
const stopService = callable<[], Status>("stop_service");
const openConfig = callable<[], boolean>("open_config");

function Content() {
  const [status, setStatus] = useState<Status>({ running: false, pid: 0, ui: false });
  const [busy, setBusy] = useState(false);

  useEffect(() => {
    let alive = true;
    const tick = async () => {
      try {
        const s = await getStatus();
        if (alive) setStatus(s);
      } catch (e) {
        console.error("Gsync: 获取状态失败", e);
      }
    };
    tick();
    const timer = setInterval(tick, 3000);
    return () => {
      alive = false;
      clearInterval(timer);
    };
  }, []);

  const toggle = async () => {
    setBusy(true);
    try {
      setStatus(status.running ? await stopService() : await startService());
    } catch (e) {
      toaster.toast({ title: "Gsync", body: `操作失败：${e}` });
    } finally {
      setBusy(false);
    }
  };

  const openUi = async () => {
    const ok = await openConfig();
    toaster.toast({
      title: "Gsync",
      body: ok ? "已在桌面模式浏览器打开配置页" : "请切换到桌面模式后访问 http://127.0.0.1:47120",
    });
  };

  const stateText = status.running
    ? `运行中${status.ui ? " · 配置页已就绪" : " · 正在启动"}`
    : "未运行";

  return (
    <PanelSection title="存档同步服务">
      <PanelSectionRow>
        <div>{stateText}</div>
      </PanelSectionRow>
      <PanelSectionRow>
        <ButtonItem layout="below" disabled={busy} onClick={toggle}>
          {status.running ? "停止同步服务" : "启动同步服务"}
        </ButtonItem>
      </PanelSectionRow>
      <PanelSectionRow>
        <ButtonItem layout="below" disabled={!status.running} onClick={openUi}>
          在桌面模式打开配置页
        </ButtonItem>
      </PanelSectionRow>
    </PanelSection>
  );
}

export default definePlugin(() => ({
  name: "Gsync",
  titleView: <div className={staticClasses.Title}>Gsync 存档同步</div>,
  content: <Content />,
  icon: <FaGamepad />,
  onDismount() {
    console.log("Gsync 插件已卸载");
  },
}));
