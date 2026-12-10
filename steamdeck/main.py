"""Gsync Steam Deck 插件后端。

职责：以子进程方式启动/停止 gsync 守护进程，并给前端提供状态查询。
配置仍然在桌面模式的网页配置页（127.0.0.1:47120）里完成。
"""

import asyncio
import os
import socket
import subprocess

import decky

UI_PORT = 47120

PLUGIN_DIR = os.path.dirname(os.path.abspath(__file__))
BINARY = os.path.join(PLUGIN_DIR, "bin", "gsync")
LOG_DIR = getattr(decky, "DECKY_PLUGIN_LOG_DIR", "/tmp")
USER_HOME = getattr(decky, "DECKY_USER_HOME", os.path.expanduser("~"))


def _port_open(port: int) -> bool:
    try:
        with socket.create_connection(("127.0.0.1", port), timeout=0.3):
            return True
    except OSError:
        return False


class Plugin:
    async def _main(self):
        self.proc = None
        decky.logger.info("Gsync 插件已加载")

    async def _unload(self):
        await self._stop()

    async def _uninstall(self):
        await self._stop()

    def _status(self) -> dict:
        running = self.proc is not None and self.proc.poll() is None
        if self.proc is not None and not running:
            self.proc = None
        return {
            "running": running,
            "pid": self.proc.pid if running else 0,
            "ui": _port_open(UI_PORT),
        }

    async def get_status(self) -> dict:
        return self._status()

    async def start_service(self) -> dict:
        if self._status()["running"]:
            return self._status()
        if not os.path.isfile(BINARY):
            raise RuntimeError("插件缺少 gsync 可执行文件（bin/gsync）")
        os.chmod(BINARY, 0o755)

        os.makedirs(LOG_DIR, exist_ok=True)
        log_file = open(os.path.join(LOG_DIR, "gsync.log"), "ab", buffering=0)
        env = os.environ.copy()
        env["GSYNC_NO_BROWSER"] = "1"

        self.proc = subprocess.Popen(
            [BINARY, "daemon", "--no-open"],
            cwd=USER_HOME,
            env=env,
            stdout=log_file,
            stderr=log_file,
            start_new_session=True,
        )
        decky.logger.info("gsync 已启动 pid=%s", self.proc.pid)
        await asyncio.sleep(1.0)
        return self._status()

    async def stop_service(self) -> dict:
        await self._stop()
        return self._status()

    async def open_config(self) -> bool:
        url = "http://127.0.0.1:%d" % UI_PORT
        try:
            subprocess.Popen(
                ["xdg-open", url],
                env=os.environ.copy(),
                start_new_session=True,
            )
            return True
        except OSError:
            return False

    async def _stop(self):
        proc = self.proc
        self.proc = None
        if proc is None or proc.poll() is not None:
            return
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=5)
        decky.logger.info("gsync 已停止")
