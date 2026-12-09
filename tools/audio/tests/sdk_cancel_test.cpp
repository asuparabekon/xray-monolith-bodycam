// SDK 4.8.1 phase-completion control; no cache is written.
// SDK_UNSAFE_CANCEL=1 reproduces the rejected native cancellation sequence.
#include <phonon.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>
#include <cassert>
#include <cstdlib>
#include <initializer_list>
#include <execinfo.h>
#include <signal.h>
#include <unistd.h>

static void IPLCALL Progress(float, void*) {}
int main()
{
	setvbuf(stdout, nullptr, _IOLBF, 0);
	signal(SIGSEGV,
		[](int)
		{
			void* frames[32];
			int n = backtrace(frames, 32);
			backtrace_symbols_fd(frames, n, 2);
			_exit(139);
		});
	IPLContextSettings settings{};
	settings.version = STEAMAUDIO_VERSION;
	IPLContext context = nullptr;
	assert(iplContextCreate(&settings, &context) == IPL_STATUS_SUCCESS);
	IPLSceneSettings scene_settings{};
	IPLEmbreeDeviceSettings es{};
	IPLEmbreeDevice embree = nullptr;
	assert(iplEmbreeDeviceCreate(context, &es, &embree) == IPL_STATUS_SUCCESS);
	scene_settings.type = IPL_SCENETYPE_EMBREE;
	scene_settings.embreeDevice = embree;
	IPLScene scene = nullptr;
	assert(iplSceneCreate(context, &scene_settings, &scene) == IPL_STATUS_SUCCESS);
	IPLVector3 vertices[] = { { -2, -2, -2 }, { 18, -2, -2 }, { -2, -2, 18 }, { 18, -2, 18 } };
	IPLTriangle triangles[] = { { { 0, 1, 2 } }, { { 1, 3, 2 } } };
	IPLMaterial material{ { .2f, .3f, .4f }, .5f, { 0, 0, 0 } };
	int indices[] = { 0, 0 };
	IPLStaticMeshSettings ms{};
	ms.numVertices = 4;
	ms.numTriangles = 2;
	ms.numMaterials = 1;
	ms.vertices = vertices;
	ms.triangles = triangles;
	ms.materialIndices = indices;
	ms.materials = &material;
	IPLStaticMesh mesh = nullptr;
	assert(iplStaticMeshCreate(scene, &ms, &mesh) == IPL_STATUS_SUCCESS);
	iplStaticMeshAdd(mesh, scene);
	iplSceneCommit(scene);
	for (bool reflection : { false, true })
		for (int delay : { 0, 50 })
		{
			std::printf("start phase=%d delay=%d\n", reflection, delay);
			IPLProbeBatch batch = nullptr;
			assert(iplProbeBatchCreate(context, &batch) == IPL_STATUS_SUCCESS);
			for (int i = 0; i < 512; ++i)
			{
				IPLSphere sphere{ { float(i % 16), float(i / 256), float((i / 16) % 16) }, 2.f };
				iplProbeBatchAddProbe(batch, sphere);
			}
			iplProbeBatchCommit(batch);
			std::atomic<bool> entered{ false };
			std::atomic<bool> finished{ false };
			std::thread worker(
				[&]
				{
					entered = true;
					if (reflection)
					{
						IPLReflectionsBakeParams p{};
						p.scene = scene;
						p.probeBatch = batch;
						p.sceneType = IPL_SCENETYPE_EMBREE;
						p.identifier.type = IPL_BAKEDDATATYPE_REFLECTIONS;
						p.identifier.variation = IPL_BAKEDDATAVARIATION_REVERB;
						p.bakeFlags = IPL_REFLECTIONSBAKEFLAGS_BAKECONVOLUTION;
						p.numRays = 65536;
						p.numDiffuseSamples = 32;
						p.numBounces = 32;
						p.simulatedDuration = 1.5f;
						p.savedDuration = 1.5f;
						p.order = 1;
						p.numThreads = 2;
						p.rayBatchSize = 16;
						p.irradianceMinDistance = 1;
						p.bakeBatchSize = 1;
						iplReflectionsBakerBake(context, &p, Progress, nullptr);
					}
					else
					{
						IPLPathBakeParams p{};
						p.scene = scene;
						p.probeBatch = batch;
						p.identifier.type = IPL_BAKEDDATATYPE_PATHING;
						p.identifier.variation = IPL_BAKEDDATAVARIATION_DYNAMIC;
						p.numSamples = 4;
						p.threshold = 1;
						p.visRange = 50;
						p.pathRange = 200;
						p.numThreads = 2;
						iplPathBakerBake(context, &p, Progress, nullptr);
					}
					finished = true;
				});
			while (!entered)
				std::this_thread::yield();
			std::this_thread::sleep_for(std::chrono::milliseconds(delay));
			const auto start = std::chrono::steady_clock::now();
			while (!finished)
			{
				if (std::getenv("SDK_UNSAFE_CANCEL"))
				{
					if (reflection)
						iplReflectionsBakerCancelBake(context);
					else
						iplPathBakerCancelBake(context);
				}
				assert(std::chrono::steady_clock::now() - start < std::chrono::seconds(10));
				std::this_thread::sleep_for(std::chrono::milliseconds(20));
			}
			worker.join();
			iplProbeBatchRelease(&batch);
			std::printf("PASS %s phase completion delay=%d ms and joined before release\n", reflection ? "reflections" : "paths", delay);
		}
	iplStaticMeshRelease(&mesh);
	iplSceneRelease(&scene);
	iplEmbreeDeviceRelease(&embree);
	iplContextRelease(&context);
}
