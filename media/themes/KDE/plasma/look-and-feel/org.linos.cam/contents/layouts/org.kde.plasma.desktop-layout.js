var dock = new Panel
dock.location = "bottom"
dock.alignment = "center"
dock.lengthMode = "fit"
dock.height = 68
dock.hiding = "none"
dock.addWidget("org.libernt.earzu.start")
dock.addWidget("org.kde.plasma.icontasks")

var bar = new Panel
bar.location = "top"
bar.alignment = "right"
bar.height = 30
bar.addWidget("org.kde.plasma.systemtray")
bar.addWidget("org.kde.plasma.digitalclock")
