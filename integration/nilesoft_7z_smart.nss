// Nilesoft Shell configuration for Smart7zLauncher (fallback for Win10 or custom context menus)
// Place or import this file into Nilesoft Shell's imports directory and update the exe path below.

menu(type='file' where=sel.count > 0 && str.equals(sel.file.ext, '.zip|.7z|.rar|.tar|.gz|.xz|.iso') title='Smart7z' image=\uE188)
{
    item(title='智慧解壓縮' cmd='C:\Path\To\Smart7zLauncher\dist\Smart7zLauncher.exe' args=sel.quote)
    item(title='智慧解壓縮（完成後移至回收筒）' cmd='C:\Path\To\Smart7zLauncher\dist\Smart7zLauncher.exe' args='--delete-after ' + sel.quote)
    item(title='檢視壓縮檔內容' cmd='C:\Path\To\Smart7zLauncher\dist\Smart7zLauncher.exe' args='--view ' + sel.quote)
}
