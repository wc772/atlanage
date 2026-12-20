param([string]$App = "$PSScriptRoot\release\AUI-Studio-1.5\AUI-Studio.exe", [switch]$Glass)
$ErrorActionPreference = 'Stop'
if ($Glass -and !$PSBoundParameters.ContainsKey('App')) {
    $App = "$PSScriptRoot\release\AUI-Studio-1.5\AUI-Glass.exe"
}
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class AuiWindow {
  public delegate bool Visitor(IntPtr h, IntPtr param);
  [DllImport("user32.dll")] public static extern bool EnumWindows(Visitor cb, IntPtr param);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h, System.Text.StringBuilder b, int n);
  [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern bool PostMessage(IntPtr h, int msg, IntPtr w, IntPtr l);
  public static IntPtr Find(uint pid) {
    IntPtr result=IntPtr.Zero;
    EnumWindows((h,p) => {
      uint actual; GetWindowThreadProcessId(h,out actual);
      if (actual != pid) return true;
      var name = new System.Text.StringBuilder(128);
      GetClassName(h,name,128);
      if (name.ToString()!="AtlanageAUI3") return true;
      result=h; return false;
    }, IntPtr.Zero);
    return result;
  }
}
'@
$process = Start-Process -FilePath $App -WorkingDirectory (Split-Path $App) -PassThru -WindowStyle Hidden
$hwnd = [IntPtr]::Zero
try {
    $until = [datetime]::UtcNow.AddSeconds(15)
    do {
        Start-Sleep -Milliseconds 150
        if ($process.HasExited) { throw "工作台提前退出: $($process.ExitCode)" }
        $hwnd = [AuiWindow]::Find($process.Id)
    } while ($hwnd -eq [IntPtr]::Zero -and [datetime]::UtcNow -lt $until)
    if ($hwnd -eq [IntPtr]::Zero) { throw '工作台未创建窗口' }
    $ae = [System.Windows.Automation.AutomationElement]
    function Find-Item([string]$Name, [string]$Id = '') {
        $test = [System.Windows.Automation.PropertyCondition]::new($ae::NameProperty,$Name)
        if ($Id) {
            $byId = [System.Windows.Automation.PropertyCondition]::new($ae::AutomationIdProperty,$Id)
            $test = [System.Windows.Automation.AndCondition]::new($test,$byId)
        }
        $limit = [datetime]::UtcNow.AddSeconds(6)
        do {
            $root = $ae::FromHandle($hwnd)
            $target = $root.FindFirst([System.Windows.Automation.TreeScope]::Descendants,$test)
            if ($target) { return $target }
            Start-Sleep -Milliseconds 100
        } while ([datetime]::UtcNow -lt $limit)
        throw "系统控件树找不到：$Name"
    }
    function Test-GlassControls {
        $null = Find-Item '蓝调潮汐'
        $scene = Find-Item '下一场景   →'
        $scene.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
        $null = Find-Item '落日余温'
        $strength = Find-Item '折射强度'
        $strength.GetCurrentPattern([System.Windows.Automation.RangeValuePattern]::Pattern).SetValue(33)
        $null = Find-Item '折射 33 像素'
    }
    if ($Glass) {
        Test-GlassControls
        Write-Output 'PASS UIA standalone glass'
        return
    }
    $button = Find-Item '主按钮'
    if ($button.Current.FrameworkId -ne 'Atlanage.AUI3' -or $button.Current.BoundingRectangle.Width -le 0) {
        throw '框架标识或屏幕矩形异常'
    }
    $button.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
    $null = Find-Item '已点击 1 次'
    Write-Output 'PASS UIA Invoke'
    $slider = Find-Item '按钮圆角' '半径调节'
    $slider.GetCurrentPattern([System.Windows.Automation.RangeValuePattern]::Pattern).SetValue(17)
    $null = Find-Item '17 px'
    Write-Output 'PASS UIA RangeValue'
    $toggle = Find-Item '深色模式'
    $pattern = $toggle.GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern)
    $pattern.Toggle()
    $until = [datetime]::UtcNow.AddSeconds(5)
    while ($pattern.Current.ToggleState -ne 'On') {
        if ([datetime]::UtcNow -ge $until) { throw '切换主题未生效' }
        Start-Sleep -Milliseconds 80
    }
    Write-Output 'PASS UIA Toggle'
    $nav = Find-Item '控件与主题'
    $nav.SetFocus()
    Start-Sleep -Milliseconds 180
    $null = [AuiWindow]::PostMessage($hwnd,256,40,0)
    $null = [AuiWindow]::PostMessage($hwnd,256,40,0)
    $edit = Find-Item '预览文字' '文字样本'
    $value = $edit.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern)
    $value.SetValue('你好')
    $edit.SetFocus()
    Start-Sleep -Milliseconds 180
    $null = [AuiWindow]::PostMessage($hwnd,258,0xD83D,0)
    $null = [AuiWindow]::PostMessage($hwnd,258,0xDE00,0)
    $until = [datetime]::UtcNow.AddSeconds(5)
    while ($value.Current.Value -ne '你好😀') {
        if ([datetime]::UtcNow -ge $until) { throw "文字读写异常：$($value.Current.Value)" }
        Start-Sleep -Milliseconds 80
    }
    Write-Output 'PASS UIA Value + WM_CHAR'
    $nav = Find-Item '文字排版'
    $nav.SetFocus()
    Start-Sleep -Milliseconds 180
    $null = [AuiWindow]::PostMessage($hwnd,256,40,0)
    $null = Find-Item '项目目录'
    $null = Find-Item '湖畔晨光'
    $null = Find-Item '2026 年 12 月 19 日'
    $null = Find-Item '恢复默认'
    $byId = [System.Windows.Automation.PropertyCondition]::new($ae::AutomationIdProperty,'文字样本')
    if ($ae::FromHandle($hwnd).FindFirst([System.Windows.Automation.TreeScope]::Descendants,$byId)) {
        throw '隐藏页的输入框仍在系统控件树中'
    }
    Write-Output 'PASS UIA navigation + hidden page'
    $nav = Find-Item '列表与日期'
    $nav.SetFocus()
    Start-Sleep -Milliseconds 180
    1..3 | ForEach-Object { $null = [AuiWindow]::PostMessage($hwnd,256,40,0) }
    $grid = Find-Item '素材明细'
    $row = Find-Item '2 · 松林小径 · 风景 · 29 MB' '项1'
    $row.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
    $null = Find-Item '已选  2 · 松林小径 · 风景 · 29 MB'
    $grid.SetFocus()
    Start-Sleep -Milliseconds 180
    $null = [AuiWindow]::PostMessage($hwnd,256,35,0)
    $null = Find-Item '当前显示  999991 – 1000000  行'
    $oldId = [System.Windows.Automation.PropertyCondition]::new($ae::AutomationIdProperty,'项1')
    if ($ae::FromHandle($hwnd).FindFirst([System.Windows.Automation.TreeScope]::Descendants,$oldId)) {
        throw '滚动后仍能访问已回收的行'
    }
    Write-Output 'PASS UIA virtual rows + End'
    $scroll = $grid.GetCurrentPattern([System.Windows.Automation.ScrollPattern]::Pattern)
    if (!$scroll.Current.VerticallyScrollable -or $scroll.Current.VerticalScrollPercent -ne 100) {
        throw '读屏滚动范围错误'
    }
    $scroll.SetScrollPercent(-1,50)
    $null = Find-Item '当前显示  499996 – 500005  行'
    $scroll.Scroll([System.Windows.Automation.ScrollAmount]::NoAmount,
                   [System.Windows.Automation.ScrollAmount]::LargeIncrement)
    $null = Find-Item '当前显示  500006 – 500015  行'
    Write-Output 'PASS UIA ScrollPattern + viewport'
    $nav = Find-Item '百万行数据'
    $nav.SetFocus()
    Start-Sleep -Milliseconds 180
    $null = [AuiWindow]::PostMessage($hwnd,256,40,0)
    $quality = Find-Item '图像质量' '质量调节'
    $number = $quality.GetCurrentPattern([System.Windows.Automation.RangeValuePattern]::Pattern)
    $number.SetValue(82)
    $favorite = Find-Item '加入收藏'
    $favorite.GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern).Toggle()
    $null = Find-Item '已收藏'
    if ($number.Current.Value -ne 82) { throw '数值控件未响应 RangeValue' }
    Write-Output 'PASS UIA numeric + toggle controls'
    $nav = Find-Item '桌面控件'
    $nav.SetFocus()
    Start-Sleep -Milliseconds 180
    $null = [AuiWindow]::PostMessage($hwnd,256,40,0)
    Test-GlassControls
    $frost = (Find-Item '磨砂玻璃').GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern)
    $frost.Toggle()
    $until = [datetime]::UtcNow.AddSeconds(5)
    while ($frost.Current.ToggleState -ne 'Off') {
        if ([datetime]::UtcNow -ge $until) { throw '磨砂玻璃未关闭' }
        Start-Sleep -Milliseconds 80
    }
    Write-Output 'PASS UIA glass scene + refraction + frost'
    $nav = Find-Item '液态玻璃'
    $nav.SetFocus()
    Start-Sleep -Milliseconds 180
    $null = [AuiWindow]::PostMessage($hwnd,256,40,0)
    $preview = Find-Item '按住试试'
    $preview.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
    $null = Find-Item '预览按钮已点击 1 次'
    $replay = Find-Item '重新显示'
    $replay.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
    $null = Find-Item '当前预设：弹入'
    Write-Output 'PASS UIA press + replay animation'
    $nav = Find-Item '动画预设'
    $nav.SetFocus()
    Start-Sleep -Milliseconds 180
    $null = [AuiWindow]::PostMessage($hwnd,256,40,0)
    $null = Find-Item '作品校对表' '稿件明细'
    $last = Find-Item '末行' '校对末尾'
    $last.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
    $null = Find-Item '1000000 · 浅滩微风 · 插画 · 待复核' '项999999'
    $null = [AuiWindow]::PostMessage($hwnd,256,113,0)
    $cell = Find-Item '第1000000行 作品名' '单元格999999_1'
    $cellValue = $cell.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern)
    $cellValue.SetValue('夜航😀')
    $until = [datetime]::UtcNow.AddSeconds(5)
    while ($cellValue.Current.Value -ne '夜航😀') {
        if ([datetime]::UtcNow -ge $until) { throw '无法修改当前单元格' }
        Start-Sleep -Milliseconds 80
    }
    $null = [AuiWindow]::PostMessage($hwnd,256,13,0)
    $null = Find-Item '1000000 · 夜航😀 · 插画 · 待复核' '项999999'
    $null = Find-Item '1 处修改'
    $cellId = [System.Windows.Automation.PropertyCondition]::new($ae::AutomationIdProperty,'单元格999999_1')
    if ($ae::FromHandle($hwnd).FindFirst([System.Windows.Automation.TreeScope]::Descendants,$cellId)) {
        throw '单元格提交后编辑框没有从无障碍树移除'
    }
    Write-Output 'PASS UIA editable cells + F2 + commit'
    $nav = Find-Item '表格编辑'
    $nav.SetFocus()
    Start-Sleep -Milliseconds 180
    $null = [AuiWindow]::PostMessage($hwnd,256,35,0)
    $writing = Find-Item '竖写内容' '竖写稿'
    $writingValue = $writing.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern)
    $before = $writingValue.Current.Value
    $writingValue.SetValue("春风`n明月")
    $null = Find-Item '5 / 120 字'
    $undo = Find-Item '撤销' '竖写撤销'
    $undo.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
    $until = [datetime]::UtcNow.AddSeconds(5)
    while ($writingValue.Current.Value -ne $before) {
        if ([datetime]::UtcNow -ge $until) { throw '竖写撤销未恢复原稿' }
        Start-Sleep -Milliseconds 80
    }
    $redo = Find-Item '重做' '竖写重做'
    $redo.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
    $null = Find-Item '5 / 120 字'
    if ($writingValue.Current.Value -ne "春风`n明月") { throw '竖写换列或重做结果错误' }
    Write-Output 'PASS UIA vertical edit + undo + redo'
} finally {
    if (!$process.HasExited -and $hwnd -ne [IntPtr]::Zero) {
        $null = [AuiWindow]::PostMessage($hwnd,16,[IntPtr]::Zero,[IntPtr]::Zero)
    }
    if (!$process.WaitForExit(5000)) { $process.Kill(); throw '工作台未正常关闭' }
}
