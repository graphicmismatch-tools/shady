@tool
# Shady Bridge for Godot. Puts a scene in res://shady for every shader that Shady sends.
extends EditorPlugin

var _box: String # the mailbox shared with Shady
var _hello: String
var _next_check := 0
var _busy := false # imports show a progress dialog, and that runs _process again
var _received := {} # shaders that Godot has yet to notice, and how often that was checked


func _enter_tree() -> void:
	if DisplayServer.get_name() == "headless":
		set_process(false)
		return
	var project := ProjectSettings.globalize_path("res://").trim_suffix("/")
	var home := OS.get_environment("USERPROFILE" if OS.get_name() == "Windows" else "HOME")
	_box = home.path_join(".shady/bridge/godot-" + project.md5_text())
	_hello = JSON.stringify({"protocol": 1, "engine": "Godot", "name": project.get_file(), "path": project,
			"version": Engine.get_version_info().string})


func _exit_tree() -> void:
	if _box:
		DirAccess.remove_absolute(_box.path_join("project.json"))


func _process(_delta: float) -> void:
	if Time.get_ticks_msec() < _next_check:
		return
	_next_check = Time.get_ticks_msec() + 500
	_write(_box.path_join("project.json"), _hello) # its age tells Shady that the editor is open
	var files := EditorInterface.get_resource_filesystem()
	if _busy or files.is_scanning() or (files.has_method("is_importing") and files.call("is_importing")):
		return
	_busy = true
	for shader: String in _received.keys():
		_received[shader] += 1
		if _import(shader) or _received[shader] > 40:
			_received.erase(shader)
			_finish(shader)
	for shader in DirAccess.get_directories_at(_box.path_join("inbox")) if DirAccess.dir_exists_absolute(_box.path_join("inbox")) else PackedStringArray():
		if FileAccess.file_exists(_box.path_join("inbox/%s/shady.json" % shader)):
			_receive(shader)
	if _received:
		files.scan()
	_busy = false


func _receive(shader: String) -> void:
	var source := _box.path_join("inbox").path_join(shader)
	var target := "res://shady".path_join(shader)
	DirAccess.make_dir_recursive_absolute(target)
	for ending: String in [".gd", "_compute.glsl", "_post.gd", "_post.glsl"]: # left over from another way of sending it
		if not FileAccess.file_exists(source.path_join(shader + ending)):
			for extra: String in ["", ".import", ".uid"]:
				if FileAccess.file_exists(target.path_join(shader + ending + extra)):
					DirAccess.remove_absolute(target.path_join(shader + ending + extra))
	for file in DirAccess.get_files_at(source):
		DirAccess.copy_absolute(source.path_join(file), target.path_join(file))
		DirAccess.remove_absolute(source.path_join(file))
	DirAccess.remove_absolute(source)
	_received[shader] = 0


# False if Godot does not know all the files yet. It ignores a scan while it is starting up.
func _import(shader: String) -> bool:
	var files := EditorInterface.get_resource_filesystem()
	var folder := "res://shady".path_join(shader)
	var imported := PackedStringArray()
	for file in DirAccess.get_files_at(folder):
		if file.get_extension() in ["glsl", "obj", "png", "bmp"]:
			if not FileAccess.file_exists(folder.path_join(file + ".import")) or files.get_file_type(folder.path_join(file)) == "":
				return false
			imported.append(folder.path_join(file))
	files.reimport_files(imported)
	return true


func _finish(shader: String) -> void:
	var folder := "res://shady".path_join(shader)
	var scene := folder.path_join(shader + ".tscn")
	var problems := PackedStringArray()
	for file in DirAccess.get_files_at(folder):
		if file.get_extension() == "glsl":
			var program := ResourceLoader.load(folder.path_join(file), "", ResourceLoader.CACHE_MODE_REPLACE) as RDShaderFile
			if program == null:
				problems.append(file + " was not imported")
			elif program.base_error:
				problems.append(file + ": " + program.base_error.get_slice("Stage '", 0).strip_edges()) # the rest is the source
			else:
				var code := program.get_spirv()
				for problem: String in [code.compile_error_compute, code.compile_error_vertex, code.compile_error_fragment]:
					if problem:
						problems.append(file + ": " + problem.get_slice("Stage '", 0).strip_edges())
	if ResourceLoader.load(scene, "", ResourceLoader.CACHE_MODE_REPLACE) == null:
		problems.append(scene + " does not load")
	var message := scene + " is ready. Drag it into a scene and run it."
	if problems:
		message = "\n".join(problems)
		push_error("Shady: " + message)
	else:
		EditorInterface.get_resource_filesystem().update_file(scene)
		EditorInterface.reload_scene_from_path(scene) if scene in EditorInterface.get_open_scenes() else EditorInterface.select_file(scene)
		print("Shady: " + message)
	_write(_box.path_join("outbox/%s.json" % shader), JSON.stringify({"ok": problems.is_empty(), "message": message}))


func _write(path: String, text: String) -> void:
	DirAccess.make_dir_recursive_absolute(path.get_base_dir())
	var file := FileAccess.open(path + ".tmp", FileAccess.WRITE)
	if file == null:
		return
	file.store_string(text)
	file.close()
	DirAccess.rename_absolute(path + ".tmp", path)
