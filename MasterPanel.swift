import SwiftUI
import UniformTypeIdentifiers

struct MasterPanel:View {
    @ObservedObject var m:Studio
    private let names=["Дорожки","Очистка","Mid / Side EQ","Тембр","Компрессор","Выход"]
    private let icons=["mic","waveform","slider.vertical.3","chart.bar","dial.low","gauge.with.dots.needle.67percent"]
    var active:[Bool] {
        let v=m.master
        return [v.stems,v.useCleanup,v.equalize,v.uniform || v.reference != nil,v.compress,true]
    }
    var body:some View {
        VStack(spacing:9) {
            HStack {
                Text("Цепочка мастеринга").font(.headline)
                Spacer()
                if let info=m.result?.master {
                    Text(info.summary).font(.system(.caption,design:.monospaced)).foregroundStyle(m.dirty ? .secondary : Color.white)
                }
                Button("Сбросить"){m.master=MasterSettings()}
            }
            HStack(spacing:12) {
                VStack(spacing:4) {
                    ForEach(0..<6,id:\.self) { i in
                        Button {
                            m.section=i
                        } label:{
                            HStack(spacing:9) {
                                Image(systemName:icons[i]).frame(width:17).foregroundStyle(m.section==i ? mint : Color.secondary)
                                Text(names[i]).fontWeight(m.section==i ? .semibold:.regular)
                                Spacer()
                                Circle().fill(active[i] ? mint:Color.white.opacity(0.13)).frame(width:6,height:6)
                            }.padding(.horizontal,11).frame(height:34)
                            .background(m.section==i ? mint.opacity(0.13) : Color.clear,in:RoundedRectangle(cornerRadius:8))
                            .contentShape(Rectangle())
                        }.buttonStyle(.plain)
                    }
                }.frame(width:172)
                VStack(alignment:.leading,spacing:9) {
                    switch m.section {
                        case 0: stems
                        case 1: cleanup
                        case 2: eq
                        case 3: tone
                        case 4: compression
                        default: output
                    }
                }.padding(.horizontal,16).frame(maxWidth:.infinity,minHeight:236,maxHeight:236,alignment:.leading)
                .background(.white.opacity(0.052),in:RoundedRectangle(cornerRadius:13))
            }
        }
    }
    func line(_ title:String,_ binding:Binding<Double>,_ range:ClosedRange<Double>=0...1,_ step:Double=0.01,_ unit:String="%")->some View {
        HStack(spacing:10){
            Text(title).lineLimit(1).frame(width:139,alignment:.leading)
            Slider(value:binding,in:range,step:step).accessibilityLabel(title)
            Text(unit=="%" ? "\(Int((binding.wrappedValue*100).rounded()))%" : String(format:step>=1 ? "%.0f %@" : (step<0.1 ? "%.2f %@" : "%.1f %@"),binding.wrappedValue,unit))
                .monospacedDigit().foregroundStyle(mint).frame(width:98,alignment:.trailing)
        }
    }
    func note(_ text:String)->some View {
        Text(text).font(.caption).foregroundStyle(.secondary).fixedSize(horizontal:false,vertical:true)
    }
    func enable(_ title:String,_ binding:Binding<Bool>)->some View {
        Toggle(title,isOn:binding).font(.headline).toggleStyle(.switch).controlSize(.small)
    }
    func file(_ title:String,_ binding:Binding<URL?>)->some View {
        HStack{
            Button(title+"…"){
                let p=NSOpenPanel()
                p.allowedContentTypes=types
                p.allowsMultipleSelection=false
                if p.runModal() == .OK {binding.wrappedValue=p.url}
            }.frame(width:139,alignment:.leading)
            if let url=binding.wrappedValue {
                Text(url.lastPathComponent).lineLimit(1).truncationMode(.middle).help(url.path)
                Spacer()
                Button {binding.wrappedValue=nil} label:{ Image(systemName:"xmark.circle.fill") }.buttonStyle(.plain).help("Убрать файл")
            } else {Text("Не выбран").foregroundStyle(.secondary)}
        }
    }
    @ViewBuilder var stems:some View {
        HStack {
            enable("Вокал и инструментал",$m.master.stems)
            Spacer()
            Text(m.master.voice==nil && m.master.music==nil ? (m.splitAvailable ? "Авто • UVR" : "Нужны файлы") : "Из файлов").foregroundStyle(mint).font(.caption)
        }
        Group {
            file("Вокал",$m.master.voice)
            file("Инструментал",$m.master.music)
            line("Голос",$m.master.voiceDB,-12...6,0.1,"дБ")
            line("Музыка",$m.master.musicDB,-12...6,0.1,"дБ")
            line("Деэссер голоса",$m.master.deEss)
        }.disabled(!m.master.stems)
        note("Без файлов UVR разделит микс локально. Можно выбрать одну или обе дорожки с тем же началом и длиной, что у оригинала.")
    }
    @ViewBuilder var cleanup:some View {
        HStack {
            enable("Очистка",$m.master.cleanup)
            if m.master.easyAudio {
                Button {m.openEditor()} label:{Label("Весь EasyAudio…",systemImage:"slider.horizontal.3")}
                    .help("Открыть все модули EasyAudio и настроить их во время прослушивания")
                if let guide=URL(string:"https://github.com/Slakwik/Clearwave/blob/main/docs/PRACTICE.ru.md") {
                    Link(destination:guide) {Image(systemName:"book")}
                        .help("Открыть руководство по EasyAudio с примерами")
                        .accessibilityLabel("Руководство по EasyAudio с примерами")
                }
            }
            Spacer()
            StableSegments(labels:["Clearwave","EasyAudio"],selected:m.master.easyAudio ? 1:0) {
                m.master.easyAudio = $0==1
                m.master.cleanup=true
            }.frame(width:244,height:26)
        }
        if m.master.easyAudio {
            if m.master.fullState != nil {
                VStack(alignment:.leading,spacing:12) {
                    Label("Настройки из редактора EasyAudio",systemImage:"checkmark.circle.fill")
                        .font(.headline).foregroundStyle(mint)
                    note("Плагин обрабатывает весь микс до эквалайзера и компрессора Clearwave. Чтобы изменить настройки, снова откройте «Весь EasyAudio».")
                    HStack {
                        Button("К быстрым настройкам"){m.master.useEditor=false}
                        Button("Только EasyAudio"){m.soloEasy()}
                            .help("Выключить остальные этапы мастеринга, кроме защиты от перегрузки")
                    }
                    note("«Разница» показывает всё, что EasyAudio убрал и добавил.")
                }.frame(height:156,alignment:.leading)
            } else {
                EasyPanel(settings:$m.master.easy,page:$m.easyPage).disabled(!m.master.cleanup)
            }
        } else {
            Group {
                StableSegments(labels:["Весь микс","Только Mid","Только Side"],selected:m.master.focus) {
                    m.master.focus=$0
                }.frame(width:518,height:26)
                line("Мерцание",$m.master.treble)
                line("Свист • нейросеть",$m.master.whistle)
            }.disabled(!m.master.cleanup)
            note("Мерцание ослабляет короткие спектральные всплески, нейросеть ищет узкие пики от 4,1 до 15 кГц. Оранжевые метки показывают срабатывания.")
            note("После расчёта выберите «Что убрано». Если слышны ноты или согласные, уменьшите интенсивность и сравните снова.")
        }
    }
    @ViewBuilder var eq:some View {
        HStack {
            enable("Динамический EQ",$m.master.equalize)
            Spacer()
            Toggle("Авто",isOn:Binding(get:{m.master.autoEQ},set:{auto in
                if !auto {m.master.manual=m.result?.master?.eq ?? m.result?.suggested ?? Advanced()}
                m.master.autoEQ=auto
            })).toggleStyle(.checkbox)
        }
        Group {
            line("Mid • сумма",$m.master.mix.mid,0...1.5)
            line("Side • разность",$m.master.mix.side,0...1.5)
            let auto=m.result?.master?.eq ?? m.result?.suggested ?? Advanced()
            HStack(spacing:5) {
                ForEach(0..<5,id:\.self) { i in
                    VStack(spacing:2) {
                        Text(["29 Гц","310 Гц","3,4 кГц","6,8 кГц","11,2 кГц"][i]).font(.caption)
                        Slider(value:m.master.autoEQ ? .constant(auto.depth[i]) : $m.master.manual.depth[i],in:0...1).disabled(m.master.autoEQ)
                        Text(String(format:"%.1f дБ",6*(m.master.autoEQ ? auto.depth[i]:m.master.manual.depth[i]))).font(.caption).monospacedDigit()
                    }
                }
            }
        }.disabled(!m.master.equalize)
        note(m.master.autoEQ ? "Авто заново подбирает пять полос после очистки. Шкалы показывают пределы ослабления до поправки Mid и Side." : "Задайте предел ослабления каждой полосы. Для моно действует только Mid.")
    }
    @ViewBuilder var tone:some View {
        enable("Выравнивание тембра",$m.master.uniform)
        line("Между частями",$m.master.tone).disabled(!m.master.uniform)
        note("Плавно сглаживает тональные скачки между фрагментами по 2 секунды. На тихих участках коррекция ослабевает.")
        Divider()
        file("Референс",$m.master.reference)
        line("Влияние",$m.master.mix.referenceAmount).disabled(m.master.reference==nil)
        note("Подберите похожий по жанру трек. Clearwave сравнит баланс восьми полос, сохраняя собственную динамику песни.")
    }
    @ViewBuilder var compression:some View {
        enable("Стереокомпрессор",$m.master.compress)
        Group {
            line("Порог",$m.master.mix.thresholdDB,-36...0,0.5,"дБ")
            line("Степень",$m.master.mix.ratio,1...5,0.05,": 1")
            line("Атака",$m.master.mix.attackMS,1...100,1,"мс")
            line("Восстановление",$m.master.mix.releaseMS,20...600,5,"мс")
        }.disabled(!m.master.compress)
        note("Оба канала получают одинаковое ослабление. Чтобы сохранить атаку ударных, увеличьте время атаки. Значение 1 к 1 отключает сжатие.")
    }
    @ViewBuilder var output:some View {
        Text("Лимитер True Peak").font(.headline)
        line("Усиление",$m.master.drive,-12...12,0.1,"дБ")
        line("Потолок",$m.master.ceiling,-6 ... -0.1,0.1,"dBTP")
        note("Четырёхкратная передискретизация и упреждение 5 мс. Если после кодирования MP3 пик превысит потолок, Clearwave повторит экспорт с меньшим усилением из исходного мастера.")
        if let info=m.result?.master {
            Divider()
            Text("До кодирования   •   "+info.summary).monospacedDigit().font(.callout)
            if m.dirty {note("Показан предыдущий расчёт. Соберите мастер заново.")}
        }
    }
}
