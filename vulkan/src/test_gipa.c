#include <dlfcn.h>
#include <stdio.h>
int main(void){
  void *h=dlopen("/data/data/com.termux/files/home/mainlineDroidPvr/vulkan/libvulkan_pvr.so",RTLD_NOW);
  if(!h){printf("dlopen failed: %s\n",dlerror());return 1;}
  void *(*gipa)(void*,const char*)=(void*(*)(void*,const char*))dlsym(h,"vkGetInstanceProcAddr");
  printf("gipa=%p\n",(void*)gipa);
  const char *names[]={"vkGetDeviceProcAddr","vkDestroyInstance","vkCreateDevice","vkGetPhysicalDeviceSparseImageFormatProperties","vkGetPhysicalDeviceProperties",NULL};
  for(int i=0;names[i];i++) printf("%s -> %p\n",names[i],gipa(NULL,names[i]));
  return 0;
}
