"""Write the bilingual Windows launchers into a release directory."""
from pathlib import Path
import sys


def write_launchers(package: Path, *, mpv=False):
    script, parameter = ('Manage', 'MpvDirectory') if mpv else ('QuickSetup', 'PotPlayerPath')
    actions = [('Manage', '组件管理', 'Manage'), ('Check', '兼容性检测', 'Diagnose'),
               ('Uninstall', '快速卸载', 'QuickRemove' if mpv else 'Uninstall')]
    if not mpv:  # mpv's Install.cmd also supports CLI arguments.
        actions.append(('Install', '快速安装', 'Install'))
    for english, chinese, action in actions:
        for name, language in [(english, ' -Language en-US'), (chinese, ' -Language zh-CN' if mpv else '')]:
            command = (f'powershell.exe -NoProfile -STA -ExecutionPolicy Bypass '
                       f'-File "%~dp0{script}.ps1"{language} -Action {action}')
            confirm = ' -ConfirmRemoval' if action == 'Uninstall' else ''
            (package / f'{name}.cmd').write_text(f'''@echo off
setlocal
set "PSModulePath="
if "%~1"=="" goto pick
{command}{confirm} -{parameter} "%~1"
goto done
:pick
{command}
:done
set "result=%errorlevel%"
pause
exit /b %result%
''', encoding='ascii', newline='\r\n')


if __name__ == '__main__':
    write_launchers(Path(sys.argv[1]))
