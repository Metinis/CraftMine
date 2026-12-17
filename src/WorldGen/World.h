#pragma once
#include <memory>
#include "WorldGen/Lod.h"
#include <glm/glm.hpp>
#include<glm/vec3.hpp>
#include"Input/Camera.h"
#include "SceneRenderer.h"
#include "Render/Backend.h"
#include <thread>
#include <cmath>
#include "Frustum.h"
#include "WorldThreading.h"

class Connection;

class Player;

class Input;

class Chunk;

class ChunkMeshGeneration;

class SceneRenderer;

class World
{
private:
    glm::vec2 playerChunkPos{};

    struct CompareChunks {
        glm::ivec2 _playerChunkPos = glm::ivec2(50,50);

		bool operator()(const glm::ivec2 chunkPos1, const glm::ivec2 chunkPos2 ) const{
			const int x1 = _playerChunkPos.x - chunkPos1.x;
			const int y1 = _playerChunkPos.y - chunkPos1.y;
			const int x2 = _playerChunkPos.x - chunkPos2.x;
			const int y2 = _playerChunkPos.y - chunkPos2.y;
			const double distance1 = sqrt(x1 * x1 + y1 * y1);
			const double distance2 = sqrt(x2 * x2 + y2 * y2);
			return distance1 > distance2;
		}
	};

	void LoadThreadDataToMain();

public:
	Frustum::FrustumPlanes frustum{};
    Player& player;
    Camera& camera;
    SceneRenderer& scene;

	static constexpr int SIZE = 1000;
	// Where new games start, and /spawn leads.
	static inline const glm::vec3 SPAWN{500.0f, static_cast<float>(Chunk::HEIGHT), 500.0f};
	static int viewDistance;

	// Joined someone else's world: chunks come from the server.
	bool remoteWorld = false;
	// Gets the edits of this player. Set in every multiplayer game, also when hosting.
	Connection* connection = nullptr;

	uint64_t lightsVersion = 1; // changes with the light sources of the loaded chunks
	std::vector<LightSource> collectLights() const;
	mutable double lastEditTime = -1e9; // last block placed or broken by a player (glfwGetTime)

	// Only while playing in the own world: a server's world must not overwrite it.
	bool savingEnabled = false;

	// How the local world's terrain is made (save/world.txt). Saves without the file are from before
	// the beta style generator and keep the classic one, so old and new chunks never meet.
	enum class Generator { Classic, Beta };
	struct Settings {
	    Generator generator = Generator::Classic;
	    uint64_t seed = 0;
	};
	Settings settings;
	// Distant terrain (LOD) past the view distance.
	std::unique_ptr<LodTerrain> lod = std::make_unique<LodTerrain>();
	LodTerrain::Source lodSource() const {
	    return settings.generator == Generator::Beta ? LodTerrain::Source::Beta : LodTerrain::Source::Classic;
	}
	// Moves the save aside (save-backup-<date>), so that the next openLocal() starts a new world.
	// Returns the backup's name, or an error message starting with "Error".
	static std::string backUpSave();

	// Asks the server (again) for chunks in view that haven't arrived. It drops chunks when busy.
	void requestMissingChunks() const;

	// Sessions: the own world (singleplayer or hosting), or the one of a server.
	void openLocal();
	void joinServer(Connection* server);
	// Saves if it is the own world, then unloads everything.
	void close();

	void receiveServerChunk(int cx, int cz, const std::vector<uint8_t>& compressedData);

	std::vector<glm::ivec2> activeChunks;	 //chunks that are currently being rendered, any loaded chunks need to be sent from thread to here
    std::vector<glm::ivec2> chunksToSortFaces;

	std::vector<BlocksToBeAdded> liquidToBeChecked;

    Chunk* chunks[SIZE*SIZE] = {nullptr};

	explicit World(Camera& _camera, SceneRenderer& _scene, Player& _player);

	void UpdateViewDistance(const glm::ivec2& cameraChunkPos);

	void GenerateChunkBuffers(std::vector<Chunk*>& addedChunks);

	Chunk* GetChunk(int x, int y) const;

    Chunk* GetChunk(glm::ivec2 pos) const;

    bool RaycastBlockPos(const glm::vec3& rayOrigin, const glm::vec3& rayDirection, glm::ivec3& result, Chunk*& currentChunk) const;

    bool RaycastBlockPos(const glm::vec3& rayOrigin, const glm::vec3& rayDirection, glm::ivec3& result, Chunk*& currentChunk, glm::ivec3& lastEmptyPos) const;

    // Returns true if a block was placed.
    bool PlaceBlocks(const glm::vec3& rayOrigin, const glm::vec3& rayDirection) const;

    // Returns true if a block was broken.
    // Returns the id of the broken block, 0 if there was none.
    unsigned char BreakBlocks(const glm::vec3& rayOrigin, const glm::vec3& rayDirection) const;

    // Sends a local edit to the server / applies one made by another player.
    void sendBlockChange(const Chunk& chunk, glm::ivec3 localPos, uint8_t blockID) const;
    void applyServerBlockChange(glm::ivec3 pos, unsigned char blockID) const;

    void renderMeshes(gfx::ChunkLayer layer) const;
    // Shadow casters for a cascade: the loaded chunks inside its box, with all their faces.
    void renderShadowCasters(gfx::ChunkLayer layer, const glm::mat4& lightViewProj) const;
    bool isWaterVisible() const;

    // Whether no solid block lies between the position and the sun.
    bool isSunlit(glm::vec3 position, const glm::vec3& sunDirection) const;
    // Fraction of directions in which the sky is visible.
    float skyVisibility(const glm::vec3& position) const;
    // Whether no solid block lies between two points (the blocks containing them are ignored).
    bool isVisible(const glm::vec3& from, const glm::vec3& to) const;

    // Inside the view frustum and not completely hidden by fog.
    bool isChunkVisible(const Chunk& chunk) const;

	// Looks again for blocks that trees of other chunks put into this one.
	void applyPendingBlocks(glm::ivec2 chunkPos) const;

	void update();

	void updateTick();

    void sortChunks();

    void sortChunks(glm::vec3 pos);

    static void saveBlocksToBeAddedToFile();

    static void loadDataFromFile();

	void deleteChunk(glm::ivec2 pos);
};


