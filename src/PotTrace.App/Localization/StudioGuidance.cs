namespace PotTrace.Localization;

internal static class StudioGuidance
{
    public static string For(bool mpv, bool modern)
    {
        var path = mpv
            ? L.T(@"在便携版目录的 portable_config\mpv.conf 中逐行设置，检查启动参数是否覆盖这些选项。")
                + "\nvo=gpu-next\ngpu-api=d3d11\ngpu-context=d3d11\nd3d11-output-mode=window\nd3d11-output-format=rgba8\nd3d11-output-csp=srgb"
            : modern
                ? L.T("PotPlayer → F5 → 视频 → 视频渲染器 → 内置 Direct3D 11 视频渲染器")
                : L.T("PotPlayer → F5 → 视频 → 视频渲染器 → 默认设置（EVR Custom Present）");
        return L.T("Studio 图像功能需要匹配的渲染器。播放统计可独立使用。") + "\n\n" + path + "\n\n" +
            L.T("保存后重启播放器。也可关闭播放器和 PotTrace，在安装器中勾选「一键环境配置」并应用。");
    }
}
