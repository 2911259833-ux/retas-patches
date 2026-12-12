using System;
using System.IO;
using AdvancedTimeSheet;
class Generate {
 static int Main(string[] args) {
  var project = Sheet.New();
  project.Name = "历史练习镜头";
  var layer = project.Layers[0];
  layer.Set(0, false, "7");
  layer.Set(4, false, "8");
  layer.Set(0, true, "1");
  layer.Set(2, true, "2");
  layer.Set(4, true, "3");
  File.WriteAllBytes("legacy-base.ats.json", Storage.Encode(project));
  for (int i=0; i<2; i++) {
   var colleague = project.Copy();
   var person = new Person{Id = "old-worker-" + i, Name = "同名人员", Color="#123456"};
   colleague.People.Add(person);
   var drawing = colleague.Layers[0].DrawingAtFrame(i*2);
   drawing.Assignee = person.Id;
   drawing.Complete = true;
   File.WriteAllBytes("legacy-worker-" + i + ".ats.json", Storage.Encode(colleague));
  }
  return 0;
 }
}
