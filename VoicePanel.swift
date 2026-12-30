import SwiftUI

struct VoiceCompare:View {
    @ObservedObject var m:Studio
    var body:some View {
        Button {
            m.cycle=m.cycle==nil ? min(m.time,max(0,m.duration-8)) : nil
            if let from=m.cycle,from<m.time {m.seek(from)}
        } label:{Label("8 с",systemImage:"repeat")}
            .foregroundStyle(m.cycle==nil ? Color.white:mint)
            .help("Повторять восемь секунд с текущей позиции")
        Toggle("Сравнять",isOn:$m.match).toggleStyle(.checkbox)
            .disabled(m.listenDelta)
            .help("Выровнять громкость при сравнении. На экспорт не влияет.")
        StableSegments(labels:["Оригинал","Голос","Что убрано"],selected:m.listenDelta ? 2 : m.before ? 0:1,choose:m.monitorVoice)
            .frame(width:289,height:26)
            .help("«Что убрано» воспроизводит разницу до коррекции тембра и громкости")
    }
}

struct VoicePanel:View {
    @ObservedObject var m:Studio
    var info:VoiceInfo? {m.result?.voice}
    var echoHint:String {
        if let echo=info?.echo {return "Повтор через \(Int((Double(echo.delay)/48).rounded())) мс"}
        return info==nil ? "Поиск эха при загрузке" : "Устойчивого эха нет"
    }
    func control(_ title:String,_ binding:Binding<Double>,_ hint:String,_ enabled:Bool=true)->some View {
        HStack(spacing:8) {
            Text(title).frame(width:112,alignment:.leading)
            Slider(value:binding,in:0...1).labelsHidden().accessibilityLabel(title)
            Text(enabled ? "\(Int((binding.wrappedValue*100).rounded())) %" : "—")
                .monospacedDigit().foregroundStyle(mint).frame(width:47,alignment:.trailing)
        }.frame(height:28).disabled(!enabled).opacity(enabled ? 1:0.52).help(hint)
    }
    var body:some View {
        VStack(spacing:12) {
            HStack(spacing:12) {
                StableSegments(labels:VoiceSettings.names,selected:m.voicePreset,choose:m.chooseVoice)
                    .frame(width:459,height:26)
                Spacer()
                Button("Сбросить"){m.chooseVoice(m.voicePreset)}
                Button {if let info {m.seek(info.focus)}} label:{
                    Label("К фрагменту",systemImage:"waveform.badge.magnifyingglass")
                }.disabled(info==nil).help("Перейти к восьми секундам, где очистка особенно заметна")
            }
            HStack(spacing:12) {
                VStack(alignment:.leading,spacing:9) {
                    Label("Помещение",systemImage:"building.columns").font(.headline)
                    control("Реверберация",$m.voice.room,"Ослабить длинные отражения после слов")
                    control("Эхо",$m.voice.echo,"Ослабить устойчивый повтор голоса",info?.echo != nil)
                    control("Фоновый шум",$m.voice.noise,"Уменьшить фоновый шум с помощью DeepFilterNet")
                    control("Гул",$m.voice.rumble,"Ослабить низкочастотный гул и рокот микрофона")
                }.padding(16).background(.white.opacity(0.055),in:RoundedRectangle(cornerRadius:14))
                VStack(alignment:.leading,spacing:9) {
                    Label("Речь",systemImage:"mic").font(.headline)
                    control("Разборчивость",$m.voice.clarity,"Подчеркнуть согласные и смягчить гулкую середину")
                    control("Свистящие",$m.voice.deEss,"Приглушить резкие «с» и «ш»")
                    control("Выравнивание",$m.voice.level,"Сгладить перепады громкости между фразами")
                    HStack {
                        Image(systemName:"waveform.path").foregroundStyle(mint)
                        Text(echoHint).foregroundStyle(.secondary)
                        Spacer()
                    }.frame(height:28)
                }.padding(16).background(.white.opacity(0.055),in:RoundedRectangle(cornerRadius:14))
            }
            HStack {
                Text("Один голос  ·  Моно  ·  48 кГц").foregroundStyle(mint)
                Spacer()
                Text("В «Что убрано» слышны слова? Снизьте «Фоновый шум» и «Реверберацию».")
                    .foregroundStyle(.secondary)
            }.font(.caption)
        }
    }
}
