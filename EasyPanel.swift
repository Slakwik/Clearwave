import SwiftUI

struct EasyPanel:View {
    @Binding var settings:EasySettings
    @Binding var page:Int

    private var presetName:String {
        EasySettings.presets.first(where:{$0.settings==settings})?.name ?? "Вручную"
    }

    private func slider(_ label:String,_ value:Binding<Double>,_ hint:String,_ upper:Double=1)->some View {
        HStack(spacing:6) {
            Text(label).lineLimit(1).frame(width:99,alignment:.leading)
            Slider(value:Binding(get:{value.wrappedValue},set:{value.wrappedValue=($0*100).rounded()/100}),in:0...upper)
                .labelsHidden().accessibilityLabel(label)
            Text("\(Int((value.wrappedValue*100).rounded())) %")
                .monospacedDigit().foregroundStyle(mint).frame(width:46,alignment:.trailing)
        }.frame(height:28).help(hint)
    }

    var body:some View {
        VStack(alignment:.leading,spacing:9) {
            HStack(spacing:12) {
                Menu {
                    ForEach(EasySettings.presets.indices,id:\.self) { i in
                        let preset=EasySettings.presets[i]
                        Button(preset.name) {settings=preset.settings;page=0}
                    }
                } label:{Text(presetName)}
                .frame(width:166).accessibilityLabel("Профиль EasyAudio")
                StableSegments(labels:["Очистка","Детали","Синтез"],selected:page) {page=$0}
                    .frame(width:272,height:26)
                Spacer(minLength:0)
                Button {settings=EasySettings();page=0} label:{Image(systemName:"arrow.counterclockwise")}
                    .help("Вернуть профиль «Suno»").accessibilityLabel("Вернуть профиль Suno")
            }
            Grid(horizontalSpacing:18,verticalSpacing:6) {
                if page==0 {
                    GridRow {
                        slider("Мерцание",$settings.strength,"Ослабить переливы и металлический призвук. Свыше 100 % обработка сильнее.",2)
                        slider("Резонансы",$settings.resonance,"Приглушить устойчивые узкие пики спектра.")
                    }
                    GridRow {
                        slider("Щелчки",$settings.clicks,"Смягчить щелчки на согласных. При 0 % модуль отключён.")
                        slider("Защита атак",$settings.transient,"Сохранить начало ударов и чёткость согласных.")
                    }
                } else if page==1 {
                    GridRow {
                        slider("Колебания",$settings.detail,"Чувствительность к быстрым изменениям спектра.")
                        slider("Маскировка",$settings.masking,"Сохранить детали, которые и так скрыты за более громкими звуками.")
                    }
                    GridRow {
                        slider("Поиск щелчков",$settings.sensitivity,"Чувствительность к щелчкам. Сначала включите их ослабление.").disabled(settings.clicks==0)
                        slider("Заполнение",$settings.fill,"Добавить тихий шум там, где после очистки появились провалы.")
                    }
                } else {
                    GridRow {
                        slider("Суббас",$settings.sub,"Синтезировать нижнюю октаву баса.")
                        slider("Гармоники НЧ",$settings.low,"Добавить обертоны баса.")
                    }
                    GridRow {
                        slider("Гармоники ВЧ",$settings.high,"Добавить верхние гармоники.")
                        slider("Воздух",$settings.air,"Синтезировать верхнюю октаву после сжатия.")
                    }
                }
            }
            HStack(spacing:12) {
                Toggle("Двойное разрешение",isOn:$settings.multi).toggleStyle(.checkbox)
                    .help("Точнее разобрать бас и сократить предэхо на высоких частотах. Расчёт займёт больше времени.")
                Divider().frame(height:14)
                Text(!settings.active ? "Все эффекты отключены." :
                    page==2 ? "Синтез добавляет новые звуки. При 0 % во всех полосах он выключен." :
                    page==1 ? "Если голос звучит глухо, ослабьте мерцание или увеличьте маскировку." :
                    "Для сравнения соберите мастер и прослушайте «Разницу».")
                    .font(.caption).foregroundStyle(.secondary).fixedSize(horizontal:false,vertical:true)
            }.frame(height:35,alignment:.leading)
        }
    }
}
