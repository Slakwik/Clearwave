import SwiftUI
import AVFoundation

extension Studio {
    func soloEasy() {
        master.equalize=false
        master.uniform=false
        master.reference=nil
        master.compress=false
        master.drive=0
        master.stems=false
        master.cleanup=true
    }

    // Only the standalone helper loads third-party code. The returned state
    // stays in this session and is also passed to the offline CLAP renderer.
    func openEditor() {
        guard mode==4,!busy else {return}
        let fm=FileManager.default
        let paths=EasyProcessor()
        let editorURL=Bundle.main.bundleURL.appendingPathComponent("Contents/Helpers/EasyEditor")
        let folder=dir.appendingPathComponent(UUID().uuidString)
        let target=folder.appendingPathComponent("apply.clapstate")
        let initial=folder.appendingPathComponent("initial.clapstate")
        let log=folder.appendingPathComponent("error.log")
        let previous=status
        do {
            guard fm.isExecutableFile(atPath:editorURL.path),fm.fileExists(atPath:paths.plugin.path) else {throw EasyError.unavailable}
            if playing {toggle()}
            try fm.createDirectory(at:folder,withIntermediateDirectories:true)
            try Data().write(to:log)
            let proc=Process()
            proc.executableURL=editorURL
            var args=[paths.plugin.path,raw?.path ?? "-",target.path,String(time)]
            if let state=master.fullState {
                try state.write(to:initial)
                args+=["--state",initial.path]
            } else {
                // In the editor leave the neutral modules available to presets.
                args+=["--quick"]+master.easy.arguments.filter {arg in
                    !["Motion On=","Shaper On=","Resynthesis On=","Stereo / MS-EQ On="].contains(where:arg.hasPrefix)
                }
            }
            proc.arguments=args
            proc.standardOutput=FileHandle.nullDevice
            proc.standardError=try FileHandle(forWritingTo:log)
            proc.terminationHandler={ process in
                DispatchQueue.main.async {
                    defer {try? FileManager.default.removeItem(at:folder)}
                    self.editor=nil;self.busy=false
                    NSApp.activate(ignoringOtherApps:true)
                    guard process.terminationReason == .exit,process.terminationStatus==0 else {
                        if process.terminationReason == .exit,process.terminationStatus==2 {self.status=previous;return}
                        let reason=(try? String(contentsOf:log,encoding:.utf8))?.split(separator:"\n").last ?? ""
                        self.status="Редактор EasyAudio закрылся с ошибкой. "+String(reason.prefix(130))
                        return
                    }
                    guard let data=try? Data(contentsOf:target), !data.isEmpty else {
                        self.status="Не удалось получить настройки EasyAudio.";return
                    }
                    self.master.editorState=data;self.master.useEditor=true;self.master.cleanup=true
                    self.status="Настройки EasyAudio приняты. Перетащите трек в окно."
                    if self.src != nil {self.process()}
                }
            }
            busy=true;editor=proc
            status=master.stems ? "В редакторе звучит исходный микс без разделения дорожек." : "Открыт редактор EasyAudio"
            try proc.run()
        } catch {
            editor=nil;busy=false;status=error.localizedDescription
            try? fm.removeItem(at:folder)
        }
    }
}
