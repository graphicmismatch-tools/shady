// Shady Bridge for Unity. Builds a prefab in Assets/Shady for every shader that Shady sends.
using System;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text;
using UnityEditor;
using UnityEditor.Rendering;
using UnityEngine;
using Object = UnityEngine.Object;

[InitializeOnLoad]
static class ShadyBridge
{
    [Serializable] class Hello { public int protocol = 1; public string engine = "Unity", name, path, version; }
    [Serializable] class Reply { public bool ok; public string message; }
    [Serializable] class Texture { public string name, file; public bool linear; }
    [Serializable] class Manifest { public string name, version; public bool post, instances; public Texture[] textures; }

    static readonly string Project = Path.GetDirectoryName(Application.dataPath).Replace('\\', '/');
    static readonly string Box; // the mailbox shared with Shady
    static double nextCheck;

    static ShadyBridge()
    {
        if (Application.isBatchMode || AssetDatabase.IsAssetImportWorkerProcess()) return;
        using MD5 md5 = MD5.Create();
        string id = BitConverter.ToString(md5.ComputeHash(Encoding.UTF8.GetBytes(Project))).Replace("-", "").ToLowerInvariant();
        Box = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), ".shady", "bridge", "unity-" + id);
        EditorApplication.update += Update;
        EditorApplication.quitting += () => File.Delete(Path.Combine(Box, "project.json"));
    }

    static void WriteJson(string path, object value)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(path));
        File.WriteAllText(path + ".tmp", JsonUtility.ToJson(value));
        File.Delete(path);
        File.Move(path + ".tmp", path);
    }

    static void Update()
    {
        if (EditorApplication.timeSinceStartup < nextCheck) return;
        nextCheck = EditorApplication.timeSinceStartup + 0.5;
        // Its age tells Shady that the editor is open.
        WriteJson(Path.Combine(Box, "project.json"), new Hello { name = Path.GetFileName(Project), path = Project, version = Application.unityVersion });
        if (EditorApplication.isCompiling || EditorApplication.isUpdating || EditorApplication.isPlayingOrWillChangePlaymode) return;

        if (Receive()) return; // new scripts have to compile first
        if (!Directory.Exists("Assets/Shady")) return;
        foreach (string file in Directory.GetFiles("Assets/Shady", "shady.json", SearchOption.AllDirectories))
        {
            var info = JsonUtility.FromJson<Manifest>(File.ReadAllText(file));
            if (SessionState.GetString("Shady." + info.name, "") == info.version) continue; // done, or failed already
            SessionState.SetString("Shady." + info.name, info.version);
            var reply = new Reply();
            try
            {
                reply.message = Build(info, Path.GetDirectoryName(file).Replace('\\', '/') + "/");
                reply.ok = true;
            }
            catch (Exception problem)
            {
                reply.message = "could not build " + info.name + ": " + problem.Message;
                Debug.LogError("Shady: " + reply.message);
            }
            if (!SessionState.GetBool("Shady.Asked." + info.name, false)) continue; // just looked after opening the project
            SessionState.EraseBool("Shady.Asked." + info.name);
            WriteJson(Path.Combine(Box, "outbox", info.name + ".json"), reply);
        }
    }

    static bool Receive()
    {
        string inbox = Path.Combine(Box, "inbox");
        if (!Directory.Exists(inbox)) return false;
        bool received = false;
        foreach (string source in Directory.GetDirectories(inbox))
        {
            if (!File.Exists(Path.Combine(source, "shady.json"))) continue;
            string name = Path.GetFileName(source), target = "Assets/Shady/" + name;
            Directory.CreateDirectory(target);
            string compute = name + ".compute"; // left over if instances are not sent any more
            if (!File.Exists(Path.Combine(source, compute))) AssetDatabase.DeleteAsset(target + "/" + compute);
            foreach (string file in Directory.GetFiles(source)) File.Copy(file, Path.Combine(target, Path.GetFileName(file)), true);
            Directory.Delete(source, true);
            SessionState.EraseString("Shady." + name);
            SessionState.SetBool("Shady.Asked." + name, true);
            received = true;
        }
        if (received) AssetDatabase.Refresh();
        return received;
    }

    static string Build(Manifest info, string folder)
    {
        string prefabPath = folder + info.name + ".prefab";
        AssetImporter existing = AssetImporter.GetAtPath(prefabPath);
        if (existing && existing.userData == info.version) return prefabPath + " is up to date.";

        bool script = info.instances || info.post;
        Type renderer = !script ? null : AssetDatabase.LoadAssetAtPath<MonoScript>(folder + info.name + "Renderer.cs")?.GetClass();
        if (script && renderer == null) throw new Exception("its script did not compile. Fix the errors in Unity's console, then send it again.");
        var compute = !info.instances ? null : AssetDatabase.LoadAssetAtPath<ComputeShader>(folder + info.name + ".compute");
        Material material = MakeMaterial(info, folder, info.name);
        Material post = info.post ? MakeMaterial(info, folder, info.name + "_post") : null;
        string[] errors = ShaderUtil.GetShaderMessages(material.shader)
            .Concat(compute ? ShaderUtil.GetComputeShaderMessages(compute) : new ShaderMessage[0])
            .Concat(post ? ShaderUtil.GetShaderMessages(post.shader) : new ShaderMessage[0])
            .Where(m => m.severity == ShaderCompilerMessageSeverity.Error)
            .Select(m => Path.GetFileName(m.file) + ":" + m.line + ": " + m.message).Distinct().ToArray();
        if (errors.Length > 0) throw new Exception(string.Join("\n", errors));

        var root = new GameObject(info.name);
        Mesh mesh = AssetDatabase.LoadAllAssetsAtPath(folder + info.name + ".obj").OfType<Mesh>().First();
        if (!info.instances)
        {
            root.AddComponent<MeshFilter>().sharedMesh = mesh;
            root.AddComponent<MeshRenderer>().sharedMaterial = material;
        }
        if (script) // without the compute shader it only runs the post pass
        {
            var fields = new SerializedObject(root.AddComponent(renderer));
            fields.FindProperty("compute").objectReferenceValue = compute;
            fields.FindProperty("material").objectReferenceValue = material;
            fields.FindProperty("mesh").objectReferenceValue = mesh;
            if (post) fields.FindProperty("postMaterial").objectReferenceValue = post;
            fields.ApplyModifiedPropertiesWithoutUndo();
        }
        PrefabUtility.SaveAsPrefabAsset(root, prefabPath);
        Object.DestroyImmediate(root);

        AssetImporter importer = AssetImporter.GetAtPath(prefabPath);
        importer.userData = info.version;
        importer.SaveAndReimport();
        AssetDatabase.SaveAssets();
        EditorGUIUtility.PingObject(AssetDatabase.LoadAssetAtPath<GameObject>(prefabPath));
        Debug.Log("Shady: " + prefabPath + " is ready.");
        return prefabPath + " is ready. Drag it into a scene.";
    }

    // Keeps the asset, so that references to it stay valid, but takes the values from the shader.
    static Material MakeMaterial(Manifest info, string folder, string name)
    {
        var fresh = new Material(AssetDatabase.LoadAssetAtPath<Shader>(folder + name + ".shader")) { name = name };
        foreach (Texture texture in info.textures.Where(t => t.file != ""))
        {
            var importer = (TextureImporter)AssetImporter.GetAtPath(folder + texture.file);
            if (importer.sRGBTexture == texture.linear || importer.wrapMode != TextureWrapMode.Repeat)
            {
                importer.sRGBTexture = !texture.linear;
                importer.wrapMode = TextureWrapMode.Repeat;
                importer.SaveAndReimport();
            }
            fresh.SetTexture(texture.name, AssetDatabase.LoadAssetAtPath<Texture2D>(folder + texture.file));
        }
        string path = folder + name + ".mat";
        var material = AssetDatabase.LoadAssetAtPath<Material>(path);
        if (!material)
        {
            AssetDatabase.CreateAsset(fresh, path);
            return fresh;
        }
        EditorUtility.CopySerialized(fresh, material);
        Object.DestroyImmediate(fresh);
        return material;
    }
}
